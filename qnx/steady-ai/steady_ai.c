/*
 * steady-ai - the neural tremor predictor. Allowed to be slow, wrong or
 * dead: the control loop never waits for it and judges every output.
 *
 * Priority 20, SCHED_RR, below everything that keeps the spoon safe.
 * Runs as its own uid/gid 1101 (steady-guard drops privileges before exec)
 * and then denies itself every procmgr ability and locks that in. It cannot
 * open /dev/servo0 (root, 0600), resize its slot, write the settings, or
 * climb above priority 63 (the whole control chain runs at 70..101):
 * run `steady-ai -t` to see each refusal.
 *
 * Driven by the sensor, not by the loop: it subscribes to /dev/imu0 for
 * every 4th sample (125 Hz), runs its own copy of the front end, and every
 * 8 ms publishes predictions of the TRUE tremor 5..40 ms ahead into the
 * /steady_pred slot (sequence lock, base sample index, horizons).
 * On start (or restart) it rebuilds its 384 ms of context from the
 * sensor's 2 s history ring, so it is useful again within milliseconds.
 *
 * Fault injection for the demo (set with steady-cmd ai ...):
 *   wild   - outputs 45 degrees      -> range check rejects it
 *   frozen - repeats old numbers     -> frozen detector rejects it
 *   late   - publishes 30 ms late    -> staleness check rejects it
 *   nan    - outputs NaN             -> NaN check rejects it
 *   hog    - burns CPU at its prio   -> the loop at 100 does not notice
 *   invert - the opposite of its own forecast: in range, fresh and plausible
 *            -> the loop's same-cycle cross-check against the WFLC drops it
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <grp.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/stat.h>

#include "../lib/steady_qnx.h"
#include "../../common/steady_shm.h"
#include "../../common/steady_sync.h"
#include "../../core/ai_model.h"
#include "../../core/frontend.h"

static int drop_privileges(void)
{
    if (getuid() == 0 || geteuid() == 0) {   /* in case we were not started by steady-guard */
        gid_t g = STEADY_AI_GID;   /* exactly what steady-guard does: no root groups left */
        if (setgroups(1, &g) != 0 || setgid(STEADY_AI_GID) != 0 || setuid(STEADY_AI_UID) != 0)
            return -1;
    }
    /* deny every ability, as root or not, and lock the denial in */
    if (procmgr_ability(0, PROCMGR_ADN_ROOT | PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY |
                               PROCMGR_AOP_LOCK | PROCMGR_AID_EOL) != EOK)
        return -1;
    return 0;
}

static void spin_ms(int ms)
{
    int64_t end = steady_now_ns() + (int64_t)ms * 1000000LL;
    while (steady_now_ns() < end) {
        /* burn CPU at our own (low) priority */
    }
}

int main(int argc, char **argv)
{
    int try_servo = 0, prio = STEADY_PRIO_AI, opt;
    while ((opt = getopt(argc, argv, "tp:")) != -1) {
        if (opt == 't') try_servo = 1;
        else if (opt == 'p') prio = atoi(optarg);
        else { fprintf(stderr, "usage: steady-ai [-t (try to open the servo)] [-p prio]\n"); return 2; }
    }

    /* Everything we will ever need is opened BEFORE the abilities are
     * dropped: after that this process cannot create a public channel,
     * change priority, map physical memory, spawn, or anything else. */
    const steady_imu_ring_t *imu = NULL;
    const steady_cmd_t *cmd = NULL;
    steady_pred_slot_t *slot = NULL;
    int imu_fd = -1, chid = -1, self = -1;
    steady_imu_subscribe_t sub;
    memset(&sub, 0, sizeof sub);
    int err;
    /* The loop owns its core: keep off it from the first instruction (our
     * start-up - exec, locking memory, rebuilding context - is the heaviest
     * thing the AI does). */
    err = steady_keep_off_cpu(steady_loop_cpu(), STEADY_CPU_SLOT_AI);
    if (err)
        fprintf(stderr, "steady-ai: cpu: %s\n", strerror(err));
    /* steady-guard already set our priority before exec. Any priority up to
     * 63 is open to every process; the control chain sits above that. */
    err = steady_set_prio(prio, SCHED_RR);
    if (err)
        fprintf(stderr, "steady-ai: priority %d: %s\n", prio, strerror(err));
    if (!try_servo) {
        imu = steady_shm_wait(STEADY_SHM_IMU, sizeof *imu, 0, 5000);
        cmd = steady_shm_wait(STEADY_SHM_CMD, sizeof *cmd, 0, 5000);
        slot = steady_shm_wait(STEADY_SHM_PRED, sizeof *slot, 1, 5000);
        imu_fd = steady_open_wait(STEADY_DEV_IMU, O_RDONLY, 5000);
        int chflags = 0;
#ifdef _NTO_CHF_PRIVATE
        chflags |= _NTO_CHF_PRIVATE;
#endif
        chid = ChannelCreate(chflags);
        self = chid >= 0 ? ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0) : -1;
        if (!imu || !cmd || !slot || imu_fd < 0 || self < 0) {
            perror("steady-ai: shm, /dev/imu0 or channel (is steady-ctl running? it creates the slot)");
            return 1;
        }
        SIGEV_PULSE_INIT(&sub.ev, self, prio, STEADY_PULSE_SAMPLE, 0);
        if (MsgRegisterEvent(&sub.ev, imu_fd) != 0) {
            perror("steady-ai: MsgRegisterEvent");
            return 1;
        }
        /* supervisor: when we die, the kernel tells steady-guard immediately */
        if (steady_guard_hello(STEADY_ROLE_AI) < 0)
            fprintf(stderr, "steady-ai: no steady-guard (unsupervised)\n");
    }

    if (drop_privileges() != 0) {
        perror("steady-ai: cannot drop privileges, refusing to run");
        return 1;
    }

    if (try_servo) {   /* isolation demo: what could a misbehaving AI do? */
        int failed = 0;
        int fd = open(STEADY_DEV_SERVO, O_WRONLY);
        if (fd >= 0) {
            printf("steady-ai (uid %d): opened %s - ISOLATION FAILED\n", (int)getuid(), STEADY_DEV_SERVO);
            close(fd);
            failed = 1;
        } else {
            printf("steady-ai (uid %d): open(%s) refused: %s\n", (int)getuid(), STEADY_DEV_SERVO, strerror(errno));
        }
        /* The AI may write its slot. May it resize it? Shrinking it would
         * fault the loop's next read, so try a harmless GROW instead: the seal
         * (shm_ctl SHMCTL_SEAL, set by steady-ctl) must refuse both. */
        int sfd = shm_open(STEADY_SHM_PRED, O_RDWR, 0);
        if (sfd < 0) {
            printf("steady-ai (uid %d): %s not open for writing (%s): run with the demo started\n",
                   (int)getuid(), STEADY_SHM_PRED, strerror(errno));
        } else {
            struct stat st;
            if (fstat(sfd, &st) == 0 && ftruncate(sfd, st.st_size + 65536) == 0) {
                printf("steady-ai (uid %d): resized %s - ISOLATION FAILED\n", (int)getuid(), STEADY_SHM_PRED);
                failed = 1;
            } else {
                printf("steady-ai (uid %d): resize of %s refused: %s\n", (int)getuid(), STEADY_SHM_PRED,
                       strerror(errno));
            }
            close(sfd);
        }
        /* May it climb above the loop? Up to 63 is open to every process, so
         * the whole control chain runs above 63; 64 needs an ability we denied. */
        err = steady_set_prio(STEADY_PRIO_UNPRIV_MAX + 1, SCHED_FIFO);
        if (err == EOK) {
            printf("steady-ai (uid %d): raised itself to priority %d - ISOLATION FAILED\n", (int)getuid(),
                   STEADY_PRIO_UNPRIV_MAX + 1);
            failed = 1;
        } else {
            printf("steady-ai (uid %d): raise to priority %d refused: %s (loop runs at %d)\n", (int)getuid(),
                   STEADY_PRIO_UNPRIV_MAX + 1, strerror(err), STEADY_PRIO_CTL);
        }
        /* May it change the operator settings (mode, loop priority, faults)? */
        int cfd = shm_open(STEADY_SHM_CMD, O_RDWR, 0);
        if (cfd >= 0) {
            printf("steady-ai (uid %d): opened %s for writing - ISOLATION FAILED\n", (int)getuid(), STEADY_SHM_CMD);
            close(cfd);
            failed = 1;
        } else {
            printf("steady-ai (uid %d): write access to %s refused: %s\n", (int)getuid(), STEADY_SHM_CMD,
                   strerror(errno));
        }
        return failed;
    }

    steady_frontend_t fe;
    steady_frontend_init(&fe);
    steady_ai_input_t in;
    steady_ai_input_reset(&in);

    /* rebuild context from the sensor's history ring */
    uint64_t wi = atomic_load_explicit(&imu->write_index, memory_order_acquire);
    uint64_t next_k = wi > STEADY_IMU_RING - 64 ? wi - (STEADY_IMU_RING - 64) : 0;
    for (; next_k < wi; next_k++) {
        const steady_imu_sample_t *s = &imu->s[next_k % STEADY_IMU_RING];
        if (s->k == next_k && steady_frontend_push(&fe, next_k, s->gyro_dps))
            steady_ai_input_push(&in, fe.dec);
    }

    sub.decimation = STEADY_DECIM;
    err = devctl(imu_fd, DCMD_STEADY_IMU_SUBSCRIBE, &sub, sizeof sub, NULL);
    if (err != EOK) {
        fprintf(stderr, "steady-ai: subscribe: %s\n", strerror(err));
        return 1;
    }
    fprintf(stderr, "steady-ai: model %s (0x%08x), uid %d, priority %d, context %s\n",
            steady_ai_model_name(), steady_ai_model_id(), (int)getuid(), prio,
            steady_ai_input_ready(&in) ? "rebuilt from history" : "filling");

    /* If an earlier AI died mid-write, the slot's sequence count is odd and
     * every read would see "busy". We are its only writer now: make it even. */
    uint32_t s0 = atomic_load_explicit(&slot->seq, memory_order_relaxed);
    if (s0 & 1u)
        atomic_store_explicit(&slot->seq, s0 + 1u, memory_order_release);

    uint32_t updates = 0, infer_max = 0;
    float frozen[STEADY_AXES][STEADY_AI_NH];
    int have_frozen = 0;
    for (;;) {
        struct _pulse p;
        if (MsgReceive(chid, &p, sizeof p, NULL) != 0)
            continue;
        uint32_t fault = atomic_load_explicit(&cmd->ai_fault, memory_order_relaxed);
        if (fault == STEADY_AI_FAULT_HOG)
            spin_ms(6);   /* 75% of one CPU at priority 20 */

        wi = atomic_load_explicit(&imu->write_index, memory_order_acquire);
        if (wi - next_k > STEADY_IMU_RING - 64) {   /* fell too far behind: restart context */
            steady_frontend_init(&fe);
            steady_ai_input_reset(&in);
            next_k = wi - (STEADY_IMU_RING - 64);
        }
        int produced = 0;
        for (; next_k < wi; next_k++) {
            const steady_imu_sample_t *s = &imu->s[next_k % STEADY_IMU_RING];
            if (s->k != next_k)
                continue;
            if (steady_frontend_push(&fe, next_k, s->gyro_dps)) {
                steady_ai_input_push(&in, fe.dec);
                produced = 1;
            }
        }
        if (!produced || !steady_ai_input_ready(&in))
            continue;

        uint64_t c0 = steady_cycles();
        float pred[STEADY_AXES][STEADY_AI_NH];
        if (steady_ai_infer(&in, pred) != 0)
            continue;
        uint32_t ns = (uint32_t)steady_cycles_to_ns(steady_cycles() - c0);
        if (ns > infer_max)
            infer_max = ns;
        steady_trace(STEADY_TRACE_AI_INFER, (int)ns, 0);

        switch (fault) {
        case STEADY_AI_FAULT_WILD:
            for (int a = 0; a < STEADY_AXES; a++)
                for (int h = 0; h < STEADY_AI_NH; h++)
                    pred[a][h] = 45.0f * (((a + h) & 1) ? 1.0f : -1.0f);
            break;
        case STEADY_AI_FAULT_FROZEN:
            if (!have_frozen) {
                memcpy(frozen, pred, sizeof frozen);
                have_frozen = 1;
            }
            memcpy(pred, frozen, sizeof frozen);
            break;
        case STEADY_AI_FAULT_NAN:
            pred[0][3] = NAN;
            break;
        case STEADY_AI_FAULT_INVERT:
            for (int a = 0; a < STEADY_AXES; a++)
                for (int h = 0; h < STEADY_AI_NH; h++)
                    pred[a][h] = -pred[a][h];
            break;
        case STEADY_AI_FAULT_LATE: {
            struct timespec d = { 0, 30000000 };
            nanosleep(&d, NULL);
            break;
        }
        default:
            break;
        }
        if (fault != STEADY_AI_FAULT_FROZEN)
            have_frozen = 0;

        steady_seq_write_begin(&slot->seq);
        slot->magic = STEADY_MAGIC_PRED;
        slot->version = STEADY_SHM_VERSION;
        slot->base_k = fe.dec_k;
        slot->base_t_ns = 0;
        slot->written_t_ns = steady_now_ns();
        slot->model_id = steady_ai_model_id();
        slot->n_h = STEADY_AI_NH;
        for (int h = 0; h < STEADY_AI_NH; h++)
            slot->h_ms[h] = steady_ai_horizon_ms(h);
        memcpy(slot->pred_deg, pred, sizeof pred);
        slot->pid = (uint32_t)getpid();
        slot->updates = ++updates;
        slot->fault = fault;
        slot->infer_ns = ns;
        slot->infer_max_ns = infer_max;
        steady_seq_write_end(&slot->seq);
    }
}
