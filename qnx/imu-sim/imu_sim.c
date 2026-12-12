/*
 * imu-sim - the wrist sensor, as a QNX resource manager at /dev/imu0.
 *
 * Priority 61, SCHED_FIFO: the highest in Steady, like a sensor ISR thread.
 * It is the system's only clock. Every 2 ms a timer pulse makes it:
 *   1. produce sample k from the patient clip (gyro only, one sample late,
 *      with bias and noise - see core/clip.c);
 *   2. publish it in /steady_imu (lock-free ring) and the simulation truth
 *      in /steady_truth (which the controller never maps);
 *   3. deliver each subscriber's registered pulse with MsgDeliverEvent(),
 *      exactly how a real driver signals "data ready". On hardware, step 1
 *      becomes InterruptAttachEvent() on the IMU's data-ready line.
 * It never blocks on a client: MsgDeliverEvent() does not wait.
 *
 * Interface (same as a real IMU driver would offer):
 *   devctl(DCMD_STEADY_IMU_SUBSCRIBE, {registered sigevent, decimation})
 *   read() blocks and returns one text line per 50 ms: `cat /dev/imu0`
 *
 * May touch: its own shm objects, the clip files. Must not: anything else.
 * If it dies: steady-ctl stops getting samples, stops commanding, and
 * servo-sim's watchdog centres the spoon (servo-sim also loses its clock,
 * so the watchdog is evaluated on its own 10 ms timer as well).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "../lib/steady_qnx.h"
#include "../../common/steady_shm.h"
#include "../../common/steady_sync.h"
#include "../../core/clip.h"

#define MAX_CLIPS   32
#define MAX_SUBS    8
#define MAX_READERS 8
#define TEXT_EVERY  25          /* one text line per 50 ms */

typedef struct { int used; int rcvid; void *ocb; struct sigevent ev; uint32_t decim; } sub_t;
typedef struct { int used; int rcvid; void *ocb; size_t nbytes; } reader_t;

static sub_t g_subs[MAX_SUBS];
static reader_t g_readers[MAX_READERS];
static steady_clip_t g_clips[MAX_CLIPS];
static int g_nclips, g_clip;
static steady_imu_model_t g_model;
static steady_imu_ring_t *g_imu;
static steady_truth_ring_t *g_truth;
static steady_cmd_t *g_cmd;
static uint64_t g_k;
static uint32_t g_deliver_fail;

static resmgr_connect_funcs_t g_connect;
static resmgr_io_funcs_t g_io;
static iofunc_attr_t g_attr;

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static int load_clips(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    char *names[MAX_CLIPS];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < MAX_CLIPS) {
        size_t l = strlen(e->d_name);
        if (l > 4 && strcmp(e->d_name + l - 4, ".stc") == 0)
            names[n++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof names[0], cmp_str);
    for (int i = 0; i < n; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        if (steady_clip_load(path, &g_clips[g_nclips]) == 0)
            g_nclips++;
        else
            fprintf(stderr, "imu-sim: skip %s (not a valid clip)\n", path);
        free(names[i]);
    }
    return g_nclips;
}

static void select_clip(int i)
{
    g_clip = i;
    g_model.clip = &g_clips[i];
    memcpy(g_truth->clip_label, g_clips[i].label, sizeof g_truth->clip_label - 1);
}

static void forget_ocb(void *ocb)
{
    for (int i = 0; i < MAX_SUBS; i++)
        if (g_subs[i].used && g_subs[i].ocb == ocb)
            g_subs[i].used = 0;
    for (int i = 0; i < MAX_READERS; i++)
        if (g_readers[i].used && g_readers[i].ocb == ocb) {
            MsgError(g_readers[i].rcvid, EBADF);
            g_readers[i].used = 0;
        }
}

/* ---- the 2 ms tick ---- */
static int on_tick(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    const uint64_t k = g_k;
    int64_t t = steady_now_ns();

    uint32_t want = atomic_load_explicit(&g_cmd->clip, memory_order_relaxed) % (uint32_t)g_nclips;
    if ((int)want != g_clip)
        select_clip((int)want);

    float gyro[STEADY_AXES], hand[STEADY_AXES], tremor[STEADY_AXES];
    steady_imu_model_sample(&g_model, k, gyro, hand, tremor);

    steady_truth_sample_t *ts = &g_truth->s[k % STEADY_IMU_RING];
    ts->k = k;
    memcpy(ts->hand_deg, hand, sizeof hand);
    memcpy(ts->tremor_deg, tremor, sizeof tremor);
    atomic_store_explicit(&g_truth->write_index, k + 1, memory_order_release);

    steady_imu_sample_t *s = &g_imu->s[k % STEADY_IMU_RING];
    s->k = k;
    s->t_ns = t;
    memcpy(s->gyro_dps, gyro, sizeof gyro);
    s->clip_id = (uint32_t)g_clip;
    s->flags = 0;
    atomic_store_explicit(&g_imu->write_index, k + 1, memory_order_release);

    /* data ready: wake subscribers, highest priority first (pulse priority
     * is part of each registered event, set by the subscriber) */
    for (int i = 0; i < MAX_SUBS; i++) {
        sub_t *sb = &g_subs[i];
        if (!sb->used || (k % sb->decim) != sb->decim - 1)
            continue;
        if (MsgDeliverEvent(sb->rcvid, &sb->ev) != 0) {
            if (g_deliver_fail++ == 0)   /* EACCES: event not registered; ESRCH: client gone */
                fprintf(stderr, "imu-sim: MsgDeliverEvent: %s (subscriber dropped)\n", strerror(errno));
            sb->used = 0;
        }
    }

    if (k % TEXT_EVERY == 0) {
        char line[96];
        int n = snprintf(line, sizeof line, "%llu %lld %+8.2f %+8.2f deg/s\n",
                         (unsigned long long)k, (long long)t, gyro[0], gyro[1]);
        for (int i = 0; i < MAX_READERS; i++) {
            reader_t *r = &g_readers[i];
            if (!r->used)
                continue;
            size_t len = (size_t)n < r->nbytes ? (size_t)n : r->nbytes;
            MsgReply(r->rcvid, (long)len, line, len);
            r->used = 0;
        }
    }
    g_k = k + 1;
    return 0;
}

/* ---- resource manager handlers ---- */
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;
    if (msg->i.nbytes == 0)
        return _RESMGR_NPARTS(0);
    for (int i = 0; i < MAX_READERS; i++)
        if (!g_readers[i].used) {   /* park the reader until the next line */
            g_readers[i] = (reader_t){ 1, ctp->rcvid, ocb, msg->i.nbytes };
            return _RESMGR_NOREPLY;
        }
    return EAGAIN;
}

static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_OCB_T *ocb)
{
    for (int i = 0; i < MAX_READERS; i++)
        if (g_readers[i].used && g_readers[i].rcvid == ctp->rcvid) {
            MsgError(g_readers[i].rcvid, EINTR);
            g_readers[i].used = 0;
            return _RESMGR_NOREPLY;
        }
    return iofunc_unblock_default(ctp, msg, ocb);
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT)
        return status;
    if (msg->i.dcmd != DCMD_STEADY_IMU_SUBSCRIBE)
        return ENOSYS;
    if (msg->i.nbytes < sizeof(steady_imu_subscribe_t))
        return EINVAL;
    const steady_imu_subscribe_t *req = _DEVCTL_DATA(msg->i);
    uint32_t decim = req->decimation;
    if (decim == 0 || decim > 64)
        return EINVAL;
    int slot = -1;
    for (int i = 0; i < MAX_SUBS; i++)
        if (g_subs[i].used && g_subs[i].ocb == ocb)
            slot = i;   /* re-subscribe replaces */
    for (int i = 0; i < MAX_SUBS && slot < 0; i++)
        if (!g_subs[i].used)
            slot = i;
    if (slot < 0)
        return EBUSY;
    g_subs[slot] = (sub_t){ 1, ctp->rcvid, ocb, req->ev, decim };
    memset(&msg->o, 0, sizeof msg->o);
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
}

static int io_close_ocb(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb)
{
    forget_ocb(ocb);
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}

int main(int argc, char **argv)
{
    const char *clip_dir = "/data/steady/clips";
    float noise = 0.5f;
    int opt;
    while ((opt = getopt(argc, argv, "d:n:")) != -1) {
        if (opt == 'd') clip_dir = optarg;
        else if (opt == 'n') noise = (float)atof(optarg);
        else { fprintf(stderr, "usage: imu-sim [-d clipdir] [-n gyro_noise_dps]\n"); return 2; }
    }
    if (load_clips(clip_dir) == 0) {
        fprintf(stderr, "imu-sim: no clips in %s\n", clip_dir);
        return 1;
    }

    g_imu = steady_shm_map(STEADY_SHM_IMU, sizeof *g_imu, 1, 1, 0644);
    g_truth = steady_shm_map(STEADY_SHM_TRUTH, sizeof *g_truth, 1, 1, 0600);   /* world only */
    g_cmd = steady_shm_map(STEADY_SHM_CMD, sizeof *g_cmd, 1, 1, 0644);
    if (!g_imu || !g_truth || !g_cmd) {
        perror("imu-sim: shm");
        return 1;
    }
    memset(g_imu, 0, sizeof *g_imu);
    memset(g_truth, 0, sizeof *g_truth);
    g_imu->magic = STEADY_MAGIC_IMU;
    g_imu->version = g_truth->version = STEADY_SHM_VERSION;
    g_truth->magic = STEADY_MAGIC_TRUTH;
    steady_imu_model_init(&g_model, &g_clips[0], (uint64_t)time(NULL), noise);
    select_clip(0);

    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("imu-sim: dispatch_create");
        return 1;
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 512;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_connect, _RESMGR_IO_NFUNCS, &g_io);
    g_io.read = io_read;
    g_io.devctl = io_devctl;
    g_io.unblock = io_unblock;
    g_io.close_ocb = io_close_ocb;
    iofunc_attr_init(&g_attr, S_IFCHR | 0444, NULL, NULL);   /* anyone may read */
    g_attr.uid = 0;
    g_attr.gid = 0;
    if (resmgr_attach(dpp, &rattr, STEADY_DEV_IMU, _FTYPE_ANY, 0, &g_connect, &g_io, &g_attr) == -1) {
        perror("imu-sim: resmgr_attach");
        return 1;
    }

    /* the 2 ms clock: a timer that sends a pulse into our own dispatch loop */
    int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_tick, NULL);
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (code < 0 || coid < 0) {
        perror("imu-sim: pulse_attach/message_connect");
        return 1;
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, STEADY_PRIO_IMU, code, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) != 0) {
        perror("imu-sim: timer_create");
        return 1;
    }
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_nsec = STEADY_PERIOD_NS;
    its.it_interval.tv_nsec = STEADY_PERIOD_NS;

    if (steady_lock_memory(64 * 1024) != 0)
        perror("imu-sim: mlockall (continuing)");
    int err = steady_set_prio(STEADY_PRIO_IMU, SCHED_FIFO);
    if (err)
        fprintf(stderr, "imu-sim: priority %d: %s\n", STEADY_PRIO_IMU, strerror(err));
    fprintf(stderr, "imu-sim: %d clip(s), tick %u ns, period %lld ns, /dev/imu0 ready\n",
            g_nclips, steady_tick_ns(), (long long)STEADY_PERIOD_NS);
    if (timer_settime(tid, 0, &its, NULL) != 0) {
        perror("imu-sim: timer_settime");
        return 1;
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        dispatch_context_t *c = dispatch_block(ctp);
        if (!c)
            continue;
        ctp = c;
        dispatch_handler(ctp);
    }
}
