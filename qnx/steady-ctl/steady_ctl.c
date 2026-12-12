/*
 * steady-ctl - the hard real-time control loop. The only process allowed
 * to move the spoon.
 *
 * Priority 100, SCHED_FIFO: above 63, the most any unprivileged process
 * (the AI included) can give itself. Pinned to the last CPU, which it owns.
 * Its channel is created with _NTO_CHF_FIXED_PRIORITY so its priority is
 * its own (operator-lowerable for the priority demo), not the priority of
 * whatever pulse woke it.
 *
 * Per 2 ms sample, driven by imu-sim's data-ready pulse:
 *   MsgReceive (the only wait)  ->  read the newest gyro sample (shm ring)
 *   -> read the AI slot (seqlock, never waits)  ->  steady_ctl_step()
 *   -> devctl() to /dev/servo0 (the only send; servo-sim runs at OUR priority)
 *   -> log the cycle (wake-up delay, compute time, deadline) to /steady_log.
 *
 * It never sends to, waits for, or even addresses steady-ai. The AI can be
 * slow, wrong, frozen, hogging the CPU or dead: the loop reads a slot, judges
 * it, and falls back to the WFLC in the same cycle.
 *
 * In the loop: no heap, no stdio, no file or network I/O (the one devctl to
 * the servo is the loop's output), bounded loops, every input range-checked,
 * every output clamped. The only formatting is a short snprintf when the
 * predictor changes, for the event list.
 *
 * If it dies: servo-sim's watchdog centres the spoon within 50 ms and
 * steady-guard restarts it (the kernel tells the guard at once). If the
 * sensor goes quiet for 100 ms, it re-subscribes, and exits (so the guard
 * restarts it) if that fails: alive but deaf is never an option.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>

#include "../lib/steady_qnx.h"
#include "../../common/steady_shm.h"
#include "../../common/steady_sync.h"
#include "../../core/actuator.h"
#include "../../core/ctl.h"

#define MAX_CATCH_UP 16   /* bounded: at most this many missed samples are integrated */
#define QUIET_NS 100000000LL   /* no sample for 100 ms: re-subscribe */

static steady_ctl_t g_ctl;   /* static: no large stack frame in the loop */

static void post(steady_events_t *ev, uint32_t code, int v, int v2, uint64_t k, const char *t)
{
    steady_event_post(ev, STEADY_ROLE_CTL, code, v, v2, steady_now_ns(), k, t);
}

int main(int argc, char **argv)
{
    int prio = STEADY_PRIO_CTL, opt;
    while ((opt = getopt(argc, argv, "p:")) != -1) {
        if (opt == 'p') prio = atoi(optarg);
        else { fprintf(stderr, "usage: steady-ctl [-p prio]\n"); return 2; }
    }

    /* ---------- start-up: everything that may block or allocate ---------- */
    const steady_imu_ring_t *imu = steady_shm_wait(STEADY_SHM_IMU, sizeof *imu, 0, 5000);
    const steady_world_t *world = steady_shm_wait(STEADY_SHM_WORLD, sizeof *world, 0, 5000);
    steady_cmd_t *cmd = steady_shm_map(STEADY_SHM_CMD, sizeof *cmd, 1, 1, 0644);
    steady_events_t *ev = steady_shm_map(STEADY_SHM_EVENTS, sizeof *ev, 1, 1, 0644);
    steady_log_ring_t *cyc_log = steady_shm_map(STEADY_SHM_LOG, sizeof *cyc_log, 1, 1, 0644);
    /* The AI's slot: created and sealed here (only this process may ever change
     * its size), owned by root, writable by the AI's group. A misbehaving AI
     * can write nonsense into it, which the loop rejects, but it cannot
     * truncate it: that would fault the loop on its next read. */
    steady_pred_slot_t *pred = steady_shm_create_sealed(STEADY_SHM_PRED, sizeof *pred, STEADY_AI_GID, 0664);
    /* who the AI is, according to steady-guard (root): the slot is used only
     * while its writer is that process */
    const steady_guard_info_t *guard = steady_shm_wait(STEADY_SHM_GUARD, sizeof *guard, 0, 2000);
    if (!guard)
        fprintf(stderr, "steady-ctl: no /steady_guard: the AI will be ignored\n");
    if (!imu || !world || !cmd || !ev || !cyc_log || !pred) {
        perror("steady-ctl: shm (are imu-sim and servo-sim running?)");
        return 1;
    }
    cyc_log->magic = STEADY_MAGIC_LOG;
    cyc_log->version = STEADY_SHM_VERSION;
    cyc_log->ctl_pid = (uint32_t)getpid();

    int servo_fd = steady_open_wait(STEADY_DEV_SERVO, O_WRONLY, 5000);
    int imu_fd = steady_open_wait(STEADY_DEV_IMU, O_RDONLY, 5000);
    if (servo_fd < 0 || imu_fd < 0) {
        perror("steady-ctl: open /dev/servo0 or /dev/imu0");
        return 1;
    }

    int chflags = _NTO_CHF_FIXED_PRIORITY;
#ifdef _NTO_CHF_PRIVATE
    chflags |= _NTO_CHF_PRIVATE;   /* nobody else may connect to the loop's channel */
#endif
    int chid = ChannelCreate(chflags);
    int self = chid >= 0 ? ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0) : -1;
    if (self < 0) {
        perror("steady-ctl: channel");
        return 1;
    }
    steady_imu_subscribe_t sub;
    memset(&sub, 0, sizeof sub);
    SIGEV_PULSE_INIT(&sub.ev, self, prio, STEADY_PULSE_SAMPLE, 0);
    if (MsgRegisterEvent(&sub.ev, imu_fd) != 0) {   /* only /dev/imu0 may wake the loop */
        perror("steady-ctl: MsgRegisterEvent");
        return 1;
    }
    if (steady_guard_hello(STEADY_ROLE_CTL) < 0)
        fprintf(stderr, "steady-ctl: no steady-guard (running unsupervised)\n");

    steady_ctl_init(&g_ctl);
    if (steady_lock_memory(128 * 1024) != 0)
        perror("steady-ctl: mlockall (continuing)");
    int err = steady_set_prio(prio, SCHED_FIFO);
    if (err)
        fprintf(stderr, "steady-ctl: priority %d: %s\n", prio, strerror(err));
    int cpu = steady_loop_cpu();
    err = steady_pin_to_cpu(cpu);
    if (err)
        fprintf(stderr, "steady-ctl: cannot pin to CPU %d: %s (continuing)\n", cpu, strerror(err));
    /* subscribe last: slow start-up work above must not queue up sample pulses */
    sub.decimation = 1;
    err = devctl(imu_fd, DCMD_STEADY_IMU_SUBSCRIBE, &sub, sizeof sub, NULL);
    if (err != EOK) {
        fprintf(stderr, "steady-ctl: subscribe: %s\n", strerror(err));
        return 1;
    }
    atomic_store(&cmd->ctl_prio, (uint32_t)prio);
    uint32_t prio_now = (uint32_t)prio;
    post(ev, STEADY_EV_START, prio, getpid(), 0, "steady-ctl started");
    fprintf(stderr, "steady-ctl: running at priority %d on CPU %d, period %lld ns\n", prio, cpu,
            (long long)STEADY_PERIOD_NS);
    const uint64_t quiet = QUIET_NS;

    /* ---------- the loop ---------- */
    uint64_t last_k = UINT64_MAX;
    uint8_t last_src = 255;
    steady_ai_view_t last_view;   /* the AI's last consistent slot, for cycles that catch it mid-write */
    memset(&last_view, 0, sizeof last_view);
    for (;;) {
        struct _pulse pulse;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &quiet, NULL);
        int rcvid = MsgReceive(chid, &pulse, sizeof pulse, NULL);
        if (rcvid > 0) {   /* nobody should send to a private channel */
            MsgError(rcvid, ENOSYS);
            continue;
        }
        if (rcvid < 0 && errno == ETIMEDOUT) {
            /* the sensor went quiet (imu-sim dropped us, or died): ask again,
             * and if that fails, exit so steady-guard starts a fresh loop */
            post(ev, STEADY_EV_DEADLINE_MISS, 0, 0, last_k, "steady-ctl: no samples for 100 ms");
            if (devctl(imu_fd, DCMD_STEADY_IMU_SUBSCRIBE, &sub, sizeof sub, NULL) != EOK)
                return 3;
            continue;
        }
        if (rcvid < 0 || pulse.code != STEADY_PULSE_SAMPLE)
            continue;
        const uint64_t c_wake = steady_cycles();
        const int64_t t_wake = steady_now_ns();
        steady_trace(STEADY_TRACE_CYCLE_START, 0, 0);

        uint64_t wi = atomic_load_explicit(&imu->write_index, memory_order_acquire);
        if (wi == 0)
            continue;
        uint64_t newest = wi - 1;
        if (last_k != UINT64_MAX && newest <= last_k)
            continue;   /* a queued pulse whose sample we already handled: nothing new */
        uint64_t first = (last_k == UINT64_MAX || newest - last_k > MAX_CATCH_UP) ? newest : last_k + 1;
        if (last_k != UINT64_MAX && newest > last_k + 1)
            atomic_fetch_add_explicit(&cyc_log->misses, newest - last_k - 1, memory_order_relaxed);

        /* operator settings: plain loads, no waiting */
        uint32_t want_prio = atomic_load_explicit(&cmd->ctl_prio, memory_order_relaxed);
        if (want_prio != prio_now && want_prio >= 1 && want_prio <= STEADY_PRIO_CTL_MAX) {
            steady_set_prio((int)want_prio, SCHED_FIFO);
            prio_now = want_prio;
        }
        steady_ctl_settings_t set;
        memset(&set, 0, sizeof set);
        set.mode = (int)atomic_load_explicit(&cmd->mode, memory_order_relaxed);
        if (set.mode == STEADY_MODE_ORACLE)
            set.mode = STEADY_MODE_AUTO;   /* no oracle on the target */
        set.extra_delay_samples = (int)(atomic_load_explicit(&cmd->extra_delay_ms, memory_order_relaxed) / 2u);

        /* the AI's slot: one consistent copy, never a wait. If the AI is in the
         * middle of writing it, keep the last consistent copy: it is judged
         * like any other (it ages, and goes stale if the AI never finishes). */
        steady_pred_slot_t slot;
        steady_ai_view_t view;
        memset(&view, 0, sizeof view);
        uint32_t ai_pid = guard ? atomic_load_explicit(&guard->pid[1], memory_order_relaxed) : 0u;
        if (steady_seq_read(pred, &slot, sizeof slot, &pred->seq)) {
            if (slot.magic == STEADY_MAGIC_PRED) {
                view.present = 1;
                view.base_k = slot.base_k;
                view.updates = slot.updates;
                view.n_h = slot.n_h;
                memcpy(view.h_ms, slot.h_ms, sizeof view.h_ms);
                memcpy(view.pred_deg, slot.pred_deg, sizeof view.pred_deg);
                view.writer = slot.pid;
            }
            last_view = view;
        } else {
            view = last_view;
        }
        if (ai_pid == 0 || view.writer != ai_pid)
            view.present = 0;   /* the AI died, or someone else wrote the slot */

        /* the actuator's schedule, from servo-sim */
        steady_world_t w;
        steady_act_info_t act = { STEADY_ACT_PROFILES[0].frame_samples, STEADY_ACT_PROFILES[0].tau_ms };
        if (steady_seq_read(world, &w, sizeof w, (_Atomic uint32_t *)&world->seq) &&
            w.frame_samples >= 1 && w.frame_samples <= 50 && isfinite(w.tau_ms)) {
            act.frame_samples = (int)w.frame_samples;
            act.tau_ms = w.tau_ms;
        }

        steady_ctl_out_t out;
        int64_t t_sample = 0;
        for (uint64_t k = first; k <= newest; k++) {   /* bounded by MAX_CATCH_UP */
            const steady_imu_sample_t *s = &imu->s[k % STEADY_IMU_RING];
            float gyro[STEADY_AXES] = { s->gyro_dps[0], s->gyro_dps[1] };
            t_sample = s->t_ns;
            if (s->k != k)
                gyro[0] = gyro[1] = NAN;   /* overwritten while we read: treat as bad */
            steady_ctl_step(&g_ctl, k, gyro, &view, &act, &set, &out);
        }
        last_k = newest;
        const uint64_t c_done = steady_cycles();

        steady_servo_cmd_t sc;
        memset(&sc, 0, sizeof sc);
        sc.k = newest;
        sc.cmd_deg[0] = out.cmd_deg[0];
        sc.cmd_deg[1] = out.cmd_deg[1];
        sc.src = out.src;
        int derr = devctl(servo_fd, DCMD_STEADY_SERVO_CMD, &sc, sizeof sc, NULL);
        const int64_t t_sent = steady_now_ns();
        steady_trace(STEADY_TRACE_CYCLE_END, (int)out.src, derr);

        /* log the cycle for steady-tap (lock-free ring) */
        uint64_t li = atomic_load_explicit(&cyc_log->write_index, memory_order_relaxed);
        steady_cycle_t *r = &cyc_log->r[li % STEADY_LOG_RING];
        r->k = newest;
        r->t_sample_ns = t_sample;
        r->wake_ns = t_wake > t_sample ? (uint32_t)(t_wake - t_sample) : 0;
        r->compute_ns = (uint32_t)steady_cycles_to_ns(c_done - c_wake);
        r->total_ns = t_sent > t_sample ? (uint32_t)(t_sent - t_sample) : 0;
        r->src = out.src;
        r->reason = out.reason;
        r->deadline_met = derr == EOK && (t_sent - t_sample) < STEADY_PERIOD_NS;
        r->prio = (uint8_t)prio_now;
        memcpy(r->cmd_deg, out.cmd_deg, sizeof r->cmd_deg);
        memcpy(r->pred_deg, out.pred_deg, sizeof r->pred_deg);
        r->horizon_ms = out.horizon_ms;
        r->wflc_hz = out.wflc_hz;
        r->err_ai = out.err_ai;
        r->err_wflc = out.err_wflc;
        r->ai_age_samples = out.ai_age_samples;
        r->extra_delay_samples = (uint32_t)set.extra_delay_samples;
        atomic_store_explicit(&cyc_log->write_index, li + 1, memory_order_release);
        atomic_fetch_add_explicit(&cyc_log->cycles, 1, memory_order_relaxed);
        if (!r->deadline_met)
            atomic_fetch_add_explicit(&cyc_log->misses, 1, memory_order_relaxed);

        if (out.src != last_src) {   /* an event per switch, with the reason */
            char t[48];
            snprintf(t, sizeof t, "%s in charge: %s", steady_src_name(out.src), steady_reason_name(out.reason));
            post(ev, STEADY_EV_SRC_SWITCH, out.src, out.reason, newest, t);
            steady_trace(STEADY_TRACE_SRC_SWITCH, out.src, out.reason);
            last_src = out.src;
        }
    }
}
