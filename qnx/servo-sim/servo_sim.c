/*
 * servo-sim - the two-axis servo in the spoon handle, and the physical
 * world around it, as a QNX resource manager at /dev/servo0.
 *
 * Priority 99, SCHED_FIFO (above 63: out of any unprivileged process's
 * reach). While it serves steady-ctl's devctl() it runs at steady-ctl's
 * priority (100): QNX priority inheritance, so nothing
 * between 99 and 100 can delay a servo command.
 *
 * /dev/servo0 is owned by root with mode 0600. steady-ai runs as uid 1101
 * with its abilities dropped, so open() fails for it: only the control
 * loop can move the spoon. Commands are also accepted only on a file
 * descriptor opened for writing.
 *
 * Each IMU sample k (its own registered pulse, priority 99) advances the
 * world to step k-1: steady-ctl had one full period to deliver the command
 * for that step. Then it publishes /steady_world for the loop and the
 * dashboard.
 *
 * Watchdog: no command for 50 ms => the actuator is centred, which turns
 * Steady into an ordinary spoon. Kill steady-ctl to see it.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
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
#include "../../core/world.h"

static steady_sim_world_t g_world;
static steady_world_t *g_pub;
static const steady_imu_ring_t *g_imu;
static const steady_truth_ring_t *g_truth;
static steady_cmd_t *g_cmd;
static steady_events_t *g_ev;
static uint64_t g_next_step;            /* next world step to compute */
static int g_started;
static int64_t g_last_sample_ns;
static uint32_t g_reset_seen, g_late_reported;

static resmgr_connect_funcs_t g_connect;
static resmgr_io_funcs_t g_io;
static iofunc_attr_t g_attr;

static void event(uint32_t code, int v, int v2, const char *text)
{
    steady_event_post(g_ev, STEADY_ROLE_SERVO, code, v, v2, steady_now_ns(), g_world.k, text);
}

static void publish(void)
{
    steady_seq_write_begin(&g_pub->seq);
    steady_world_export(&g_world, g_pub);
    memcpy(g_pub->clip_label, g_truth->clip_label, sizeof g_pub->clip_label);
    steady_seq_write_end(&g_pub->seq);
}

static void apply_settings(void)
{
    uint32_t prof = atomic_load_explicit(&g_cmd->profile, memory_order_relaxed);
    if ((int)prof != g_world.profile && prof < STEADY_ACT_NPROFILES) {
        steady_world_set_profile(&g_world, (int)prof);
        event(STEADY_EV_SETTING, (int)prof, 0, prof ? "actuator: digital servo" : "actuator: hobby servo");
    }
    uint32_t rs = atomic_load_explicit(&g_cmd->reset_counters, memory_order_relaxed);
    if (rs != g_reset_seen) {
        g_reset_seen = rs;
        steady_world_reset_counters(&g_world);
    }
}

/* IMU sample pulse: advance the world up to the step before the newest sample */
static int on_sample(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    uint64_t wi = atomic_load_explicit(&g_truth->write_index, memory_order_acquire);
    if (wi < 2)
        return 0;
    uint64_t target = wi - 2;   /* newest sample is wi-1; step the one before it */
    if (!g_started || target + STEADY_IMU_RING / 2 < g_next_step || target >= g_next_step + STEADY_IMU_RING / 2) {
        g_next_step = target;   /* first run or a gap: resynchronise */
        g_started = 1;
    }
    apply_settings();
    for (int guard = 0; g_next_step <= target && guard < 16; guard++, g_next_step++) {
        const steady_truth_sample_t *t = &g_truth->s[g_next_step % STEADY_IMU_RING];
        if (t->k != g_next_step)
            continue;   /* overwritten: skip */
        int fl = steady_world_step(&g_world, g_next_step, t->hand_deg, t->tremor_deg);
        if (fl & STEADY_WORLD_SAFE_ENTER)
            event(STEADY_EV_WATCHDOG_SAFE, (int)g_world.watchdog_trips, 0, "watchdog: no command for 50 ms, spoon centred");
        if (fl & STEADY_WORLD_SAFE_EXIT)
            event(STEADY_EV_WATCHDOG_CLEAR, 0, 0, "commands back: cancelling resumed");
        if ((fl & STEADY_WORLD_LATE) && g_world.late_cmds - g_late_reported >= 1 &&
            g_world.late_cmds < g_late_reported + 1000) {
            if (g_world.late_cmds == 1 || g_world.late_cmds % 100 == 0) {
                char txt[48];
                snprintf(txt, sizeof txt, "late servo commands: %u", g_world.late_cmds);
                event(STEADY_EV_CMD_LATE, (int)g_world.late_cmds, 0, txt);
            }
            g_late_reported = g_world.late_cmds;
        }
    }
    g_last_sample_ns = steady_now_ns();
    publish();
    return 0;
}

/* 10 ms housekeeping: if the sensor itself stops, centre the spoon */
static int on_timer(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    if (g_started && !g_world.safe && steady_now_ns() - g_last_sample_ns > 50000000LL) {
        g_world.safe = 1;
        g_world.watchdog_trips++;
        g_world.act.latched[0] = g_world.act.latched[1] = 0.0f;
        g_world.act.pos[0] = g_world.act.pos[1] = 0.0f;
        event(STEADY_EV_WATCHDOG_SAFE, (int)g_world.watchdog_trips, 1, "watchdog: sensor silent, spoon centred");
        publish();
    }
    return 0;
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT)
        return status;
    if (msg->i.dcmd != DCMD_STEADY_SERVO_CMD)
        return ENOSYS;
    if (!(ocb->ioflag & _IO_FLAG_WR))
        return EBADF;   /* commands only on a descriptor opened for writing */
    if (msg->i.nbytes < sizeof(steady_servo_cmd_t))
        return EINVAL;
    const steady_servo_cmd_t *c = _DEVCTL_DATA(msg->i);
    if (steady_world_command(&g_world, c->k, c->cmd_deg) != 0)
        return EINVAL;   /* NaN or out of order: refused, previous command stands */
    memset(&msg->o, 0, sizeof msg->o);
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o);
}

int main(void)
{
    g_pub = steady_shm_map(STEADY_SHM_WORLD, sizeof *g_pub, 1, 1, 0644);
    g_cmd = steady_shm_map(STEADY_SHM_CMD, sizeof *g_cmd, 1, 1, 0644);
    g_ev = steady_shm_map(STEADY_SHM_EVENTS, sizeof *g_ev, 1, 1, 0644);
    g_imu = steady_shm_wait(STEADY_SHM_IMU, sizeof *g_imu, 0, 5000);
    g_truth = steady_shm_wait(STEADY_SHM_TRUTH, sizeof *g_truth, 0, 5000);
    if (!g_pub || !g_cmd || !g_ev || !g_imu || !g_truth) {
        perror("servo-sim: shm (is imu-sim running?)");
        return 1;
    }
    memset(g_pub, 0, sizeof *g_pub);
    if (g_ev->magic != STEADY_MAGIC_EVENTS) {
        g_ev->magic = STEADY_MAGIC_EVENTS;
        g_ev->version = STEADY_SHM_VERSION;
    }
    uint32_t prof = atomic_load(&g_cmd->profile);
    steady_world_init(&g_world, prof < STEADY_ACT_NPROFILES ? (int)prof : STEADY_ACT_HOBBY);
    g_reset_seen = atomic_load(&g_cmd->reset_counters);
    publish();

    dispatch_t *dpp = dispatch_create();
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 512;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_connect, _RESMGR_IO_NFUNCS, &g_io);
    g_io.devctl = io_devctl;
    iofunc_attr_init(&g_attr, S_IFCHR | 0600, NULL, NULL);   /* root only */
    g_attr.uid = 0;
    g_attr.gid = 0;
    if (!dpp || resmgr_attach(dpp, &rattr, STEADY_DEV_SERVO, _FTYPE_ANY, 0, &g_connect, &g_io, &g_attr) == -1) {
        perror("servo-sim: resmgr_attach");
        return 1;
    }

    /* subscribe to the sensor: every sample, at our own priority */
    int sample_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_sample, NULL);
    int timer_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_timer, NULL);
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    int imu_fd = steady_open_wait(STEADY_DEV_IMU, O_RDONLY, 5000);
    if (sample_code < 0 || timer_code < 0 || coid < 0 || imu_fd < 0) {
        perror("servo-sim: connect to /dev/imu0");
        return 1;
    }
    steady_imu_subscribe_t sub;
    memset(&sub, 0, sizeof sub);
    SIGEV_PULSE_INIT(&sub.ev, coid, STEADY_PRIO_SERVO, sample_code, 0);
    /* QNX 8.0 delivers only registered events: the sensor may send this
     * pulse, nobody else can, and it cannot be altered on the way */
    if (MsgRegisterEvent(&sub.ev, imu_fd) != 0) {
        perror("servo-sim: MsgRegisterEvent");
        return 1;
    }
    sub.decimation = 1;
    int err = devctl(imu_fd, DCMD_STEADY_IMU_SUBSCRIBE, &sub, sizeof sub, NULL);
    if (err != EOK) {
        fprintf(stderr, "servo-sim: subscribe: %s\n", strerror(err));
        return 1;
    }

    struct sigevent tev;
    SIGEV_PULSE_INIT(&tev, coid, STEADY_PRIO_SERVO, timer_code, 0);
    timer_t tid;
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_nsec = its.it_interval.tv_nsec = 10000000;
    if (timer_create(CLOCK_MONOTONIC, &tev, &tid) != 0 || timer_settime(tid, 0, &its, NULL) != 0)
        perror("servo-sim: housekeeping timer (continuing)");

    if (steady_lock_memory(64 * 1024) != 0)
        perror("servo-sim: mlockall (continuing)");
    err = steady_set_prio(STEADY_PRIO_SERVO, SCHED_FIFO);
    if (err)
        fprintf(stderr, "servo-sim: priority: %s\n", strerror(err));
    event(STEADY_EV_START, 0, 0, "servo-sim ready: /dev/servo0");
    fprintf(stderr, "servo-sim: /dev/servo0 ready (mode 0600), profile %s\n", g_world.act.p->name);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        dispatch_context_t *c = dispatch_block(ctp);
        if (!c)
            continue;
        ctp = c;
        dispatch_handler(ctp);
    }
}
