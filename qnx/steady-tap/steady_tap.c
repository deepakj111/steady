/*
 * steady-tap - telemetry and recorder. Lowest priority in Steady (10, RR).
 *
 * Reads, never writes, the loop's shared memory and streams JSON lines over
 * TCP (port 7400) for the dashboard: spoon state 50 times a second, events
 * as they happen, and once a second a histogram of steady-ctl's wake-up
 * delay. One-way: nothing received on the socket changes the system; the
 * operator changes settings with steady-cmd, as root, on the target.
 *
 * Also:
 *   - fault capture: when a process dies, the watchdog trips or the loop
 *     enters the safe state, the last 2 s of control cycles are written to
 *     /data/steady/faults/fault-NNN.csv (from the in-memory log ring; the
 *     newest 32 are kept);
 *   - recording: `steady-cmd record start NAME` writes every cycle to
 *     /data/steady/rec/NAME.csv until `steady-cmd record stop`;
 *   - `steady-tap -s` prints a one-shot timing summary and exits.
 * Being slow or dead costs the control loop nothing: it only ever reads.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include "../lib/steady_qnx.h"
#include "../../common/steady_shm.h"
#include "../../common/steady_sync.h"
#include "../../core/telemetry.h"

#define MAX_CLIENTS 4
#define TELEM_MS    20
#define DATA_DIR    "/data/steady"

static const steady_world_t *g_world;
static const steady_log_ring_t *g_log;
static const steady_pred_slot_t *g_pred;
static const steady_guard_info_t *g_guard;
static const steady_cmd_t *g_cmd;
static steady_events_t *g_ev;
static int g_clients[MAX_CLIENTS];

static void broadcast(const char *line, size_t n)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (g_clients[i] < 0)
            continue;
        ssize_t r = send(g_clients[i], line, n, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            close(g_clients[i]);
            g_clients[i] = -1;
        }
    }
}

static void csv_header(FILE *f)
{
    fprintf(f, "k,t_sample_ns,wake_ns,compute_ns,total_ns,deadline_met,prio,src,reason,"
               "cmd0,cmd1,pred0,pred1,horizon_ms,wflc_hz,err_ai,err_wflc,ai_age,extra_delay\n");
}

static void csv_row(FILE *f, const steady_cycle_t *r)
{
    fprintf(f, "%llu,%lld,%u,%u,%u,%u,%u,%u,%u,%.4f,%.4f,%.4f,%.4f,%.2f,%.3f,%.5f,%.5f,%u,%u\n",
            (unsigned long long)r->k, (long long)r->t_sample_ns, r->wake_ns, r->compute_ns,
            r->total_ns, r->deadline_met, r->prio, r->src, r->reason, r->cmd_deg[0], r->cmd_deg[1],
            r->pred_deg[0], r->pred_deg[1], r->horizon_ms, r->wflc_hz, r->err_ai, r->err_wflc,
            r->ai_age_samples, r->extra_delay_samples);
}

/* copy one record; 0 if it was overwritten while we read */
static int get_cycle(uint64_t i, steady_cycle_t *out)
{
    uint64_t wi = atomic_load_explicit(&g_log->write_index, memory_order_acquire);
    if (i >= wi || wi - i > STEADY_LOG_RING - 16)
        return 0;
    memcpy(out, &g_log->r[i % STEADY_LOG_RING], sizeof *out);
    atomic_thread_fence(memory_order_acquire);
    wi = atomic_load_explicit(&g_log->write_index, memory_order_relaxed);
    return wi - i <= STEADY_LOG_RING - 16 && out->k != 0;
}

#define FAULT_KEEP 32   /* the newest 32 captures (~3.5 MB); older ones are overwritten */

static void save_fault(const char *why)
{
    static int n;
    char path[128];
    mkdir(DATA_DIR "/faults", 0755);
    snprintf(path, sizeof path, DATA_DIR "/faults/fault-%03d.csv", n++ % FAULT_KEEP);
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "# %s\n", why);
    csv_header(f);
    uint64_t wi = atomic_load_explicit(&g_log->write_index, memory_order_acquire);
    uint64_t from = wi > 1000 ? wi - 1000 : 0;   /* last 2 s */
    steady_cycle_t r;
    for (uint64_t i = from; i < wi; i++)
        if (get_cycle(i, &r))
            csv_row(f, &r);
    int bad = ferror(f);
    if (fclose(f) != 0 || bad)
        return;   /* disk full or failing: no "saved" event for a capture that is not there */
    char t[48];
    snprintf(t, sizeof t, "fault capture: %.30s", strrchr(path, '/') + 1);
    steady_event_post(g_ev, STEADY_ROLE_TAP, STEADY_EV_FAULT_SAVED, n - 1, 0, steady_now_ns(), 0, t);
}

static int summary(void)
{
    steady_hist_t wake, total;
    memset(&wake, 0, sizeof wake);
    memset(&total, 0, sizeof total);
    uint64_t wi = atomic_load(&g_log->write_index), from = wi > 4000 ? wi - 4000 : 0, met = 0, n = 0;
    uint32_t cmax = 0;
    uint64_t first_k = 0, last_k = 0, skipped = 0;
    steady_cycle_t r;
    for (uint64_t i = from; i < wi; i++) {
        if (!get_cycle(i, &r))
            continue;
        if (n == 0)
            first_k = r.k;
        else if (r.k > last_k + 1)
            skipped += r.k - last_k - 1;   /* samples the loop never ran for */
        last_k = r.k;
        steady_hist_add(&wake, r.wake_ns);
        steady_hist_add(&total, r.total_ns);
        if (r.compute_ns > cmax)
            cmax = r.compute_ns;
        met += r.deadline_met;
        n++;
    }
    printf("last %llu cycles (%.1f s): deadline met %llu, missed %llu, samples skipped %llu\n",
           (unsigned long long)n, n ? (double)(last_k - first_k + 1) * STEADY_DT_S : 0.0,
           (unsigned long long)met, (unsigned long long)(n - met), (unsigned long long)skipped);
    printf("  wake-up delay  p50 %6u us  p99 %6u us  max %6u us\n",
           steady_hist_percentile_ns(&wake, 0.5) / 1000, steady_hist_percentile_ns(&wake, 0.99) / 1000,
           wake.max_ns / 1000);
    printf("  sample->servo  p50 %6u us  p99 %6u us  max %6u us\n",
           steady_hist_percentile_ns(&total, 0.5) / 1000, steady_hist_percentile_ns(&total, 0.99) / 1000,
           total.max_ns / 1000);
    printf("  compute max %u us (budget %lld us); all-time cycles %llu, misses %llu\n", cmax / 1000,
           (long long)STEADY_CTL_BUDGET_NS / 1000, (unsigned long long)atomic_load(&g_log->cycles),
           (unsigned long long)atomic_load(&g_log->misses));
    /* the first hop: how late imu-sim itself ran (already inside every number
     * above, since samples are stamped when they were due), over its 2 s ring */
    const steady_imu_ring_t *imu = steady_shm_map(STEADY_SHM_IMU, sizeof *imu, 0, 0, 0);
    if (imu) {
        uint64_t iw = atomic_load(&imu->write_index), lo = iw > 1000 ? iw - 1000 : 0;
        uint32_t lmax = 0, over = 0;
        for (uint64_t i = lo; i < iw; i++) {
            uint32_t l = imu->s[i % STEADY_IMU_RING].late_ns;
            lmax = l > lmax ? l : lmax;
            over += l > STEADY_PERIOD_NS / 2;
        }
        printf("  sensor (imu-sim) lateness, last 2 s: max %u us, %u samples over 1 ms\n", lmax / 1000, over);
    }
    steady_world_t w;
    if (steady_seq_read(g_world, &w, sizeof w, (_Atomic uint32_t *)&g_world->seq))
        printf("  servo side (servo-sim's own count): late commands %u, watchdog trips %u\n", w.late_cmds,
               w.watchdog_trips);
    return 0;
}

int main(int argc, char **argv)
{
    int port = STEADY_TELEMETRY_PORT, one_shot = 0, opt;
    while ((opt = getopt(argc, argv, "p:s")) != -1) {
        if (opt == 'p') port = atoi(optarg);
        else if (opt == 's') one_shot = 1;
        else { fprintf(stderr, "usage: steady-tap [-p port] [-s (summary)]\n"); return 2; }
    }
    g_world = steady_shm_wait(STEADY_SHM_WORLD, sizeof *g_world, 0, 5000);
    g_log = steady_shm_wait(STEADY_SHM_LOG, sizeof *g_log, 0, 5000);
    g_cmd = steady_shm_wait(STEADY_SHM_CMD, sizeof *g_cmd, 0, 5000);
    g_pred = steady_shm_wait(STEADY_SHM_PRED, sizeof *g_pred, 0, 5000);
    g_ev = steady_shm_map(STEADY_SHM_EVENTS, sizeof *g_ev, 1, 1, 0644);
    if (!g_world || !g_log || !g_cmd || !g_pred || !g_ev) {
        perror("steady-tap: shm (is the demo running?)");
        return 1;
    }
    if (one_shot)
        return summary();
    int err = steady_keep_off_cpu(steady_loop_cpu(), STEADY_CPU_SLOT_TAP);   /* the loop owns its core */
    if (err)
        fprintf(stderr, "steady-tap: cpu: %s\n", strerror(err));

    signal(SIGPIPE, SIG_IGN);
    steady_set_prio(STEADY_PRIO_TAP, SCHED_RR);
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int on = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);   /* QEMU user networking forwards to here */
    if (lfd < 0 || bind(lfd, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(lfd, 4) != 0) {
        perror("steady-tap: listen");
        return 1;
    }
    fcntl(lfd, F_SETFL, O_NONBLOCK);
    for (int i = 0; i < MAX_CLIENTS; i++)
        g_clients[i] = -1;
    fprintf(stderr, "steady-tap: telemetry on TCP port %d (read-only)\n", port);
    mkdir(DATA_DIR, 0755);

    uint32_t ev_read = atomic_load(&g_ev->ticket);
    uint64_t log_read = atomic_load(&g_log->write_index);
    steady_hist_t hist;
    memset(&hist, 0, sizeof hist);
    uint32_t ticks = 0, compute_max = 0, total_max = 0;
    FILE *rec = NULL;
    int rec_failed = 0;   /* a write failed (disk full?): stay stopped until "record stop" */
    static char line[8192];
    steady_cycle_t last;
    memset(&last, 0, sizeof last);

    for (;;) {
        struct timespec d = { 0, TELEM_MS * 1000000L };
        nanosleep(&d, NULL);
        ticks++;

        int nfd;
        while ((nfd = accept(lfd, NULL, NULL)) >= 0) {
            int placed = 0;
            fcntl(nfd, F_SETFL, O_NONBLOCK);
            for (int i = 0; i < MAX_CLIENTS && !placed; i++)
                if (g_clients[i] < 0) {
                    g_clients[i] = nfd;
                    placed = 1;
                }
            if (!placed)
                close(nfd);
        }
        /* drain and ignore anything clients send: telemetry is one-way */
        for (int i = 0; i < MAX_CLIENTS; i++) {
            char junk[256];
            if (g_clients[i] >= 0 && recv(g_clients[i], junk, sizeof junk, MSG_DONTWAIT) == 0) {
                close(g_clients[i]);
                g_clients[i] = -1;
            }
        }

        /* new control cycles: histogram, recording */
        uint32_t want_rec = atomic_load_explicit(&g_cmd->record, memory_order_relaxed);
        if (!want_rec)
            rec_failed = 0;
        if (want_rec && !rec && !rec_failed) {
            char name[33], path[128];
            memcpy(name, g_cmd->record_name, 32);
            name[32] = '\0';
            for (char *p = name; *p; p++)
                if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
                    *p = '_';
            mkdir(DATA_DIR "/rec", 0755);
            snprintf(path, sizeof path, DATA_DIR "/rec/%s.csv", name[0] ? name : "run");
            rec = fopen(path, "w");
            if (rec)
                csv_header(rec);
            else
                rec_failed = 1;
        } else if (!want_rec && rec) {
            fclose(rec);
            rec = NULL;
        }
        uint64_t wi = atomic_load_explicit(&g_log->write_index, memory_order_acquire);
        if (wi - log_read > STEADY_LOG_RING - 16)
            log_read = wi - (STEADY_LOG_RING - 16);   /* we fell behind: skip */
        steady_cycle_t r;
        for (; log_read < wi; log_read++) {
            if (!get_cycle(log_read, &r))
                continue;
            steady_hist_add(&hist, r.wake_ns);
            if (r.compute_ns > compute_max)
                compute_max = r.compute_ns;
            if (r.total_ns > total_max)
                total_max = r.total_ns;
            if (rec)
                csv_row(rec, &r);
            last = r;
        }
        if (rec && ferror(rec)) {   /* never fill the disk silently */
            fclose(rec);
            rec = NULL;
            rec_failed = 1;
            steady_event_post(g_ev, STEADY_ROLE_TAP, STEADY_EV_SETTING, 0, 0, steady_now_ns(), 0,
                              "recording stopped: write failed (disk full?)");
        }

        /* events: forward, and capture faults */
        steady_event_t e;
        uint32_t tk = atomic_load(&g_ev->ticket);
        if (tk - ev_read > STEADY_EVENTS_RING)
            ev_read = tk - STEADY_EVENTS_RING;
        for (; ev_read != tk; ev_read++) {
            if (!steady_event_get(g_ev, ev_read, &e))
                continue;
            int n = steady_event_json(line, sizeof line, &e);
            if (n > 0)
                broadcast(line, (size_t)n);
            if (e.code == STEADY_EV_PROC_DIED || e.code == STEADY_EV_WATCHDOG_SAFE ||
                (e.code == STEADY_EV_SRC_SWITCH && e.value == STEADY_SRC_SAFE))
                save_fault(e.text);
        }

        /* telemetry line */
        steady_telem_t t;
        memset(&t, 0, sizeof t);
        t.origin = "qnx";
        t.t_ns = steady_now_ns();
        if (!steady_seq_read(g_world, &t.world, sizeof t.world, (_Atomic uint32_t *)&g_world->seq))
            continue;   /* writer busy: next tick */
        t.k = last.k;
        t.src = last.src;
        t.reason = last.reason;
        t.horizon_ms = last.horizon_ms;
        t.wflc_hz = last.wflc_hz;
        t.err_ai = last.err_ai;
        t.err_wflc = last.err_wflc;
        memcpy(t.pred_deg, last.pred_deg, sizeof t.pred_deg);
        memcpy(t.cmd_deg, last.cmd_deg, sizeof t.cmd_deg);
        t.ai_age_samples = last.ai_age_samples;
        t.cycles = atomic_load(&g_log->cycles);
        t.misses = atomic_load(&g_log->misses);
        t.wake_p50_ns = steady_hist_percentile_ns(&hist, 0.5);
        t.wake_p99_ns = steady_hist_percentile_ns(&hist, 0.99);
        t.wake_max_ns = hist.max_ns;
        t.compute_max_ns = compute_max;
        t.total_max_ns = total_max;
        if (!g_guard)   /* the AI's pid as steady-guard knows it, not as the AI says */
            g_guard = steady_shm_map(STEADY_SHM_GUARD, sizeof *g_guard, 0, 0, 0);
        steady_pred_slot_t ps;
        if (steady_seq_read(g_pred, &ps, sizeof ps, (_Atomic uint32_t *)&g_pred->seq) &&
            ps.magic == STEADY_MAGIC_PRED) {
            uint32_t gpid = g_guard && g_guard->magic == STEADY_MAGIC_GUARD ? atomic_load(&g_guard->pid[1]) : 0u;
            t.ai_alive = gpid != 0 && ps.pid == gpid && last.ai_age_samples <= STEADY_AI_MAX_AGE_SAMPLES;
            t.ai_updates = ps.updates;
            t.ai_infer_max_ns = ps.infer_max_ns;
            t.ai_model_id = ps.model_id;
        }
        if (g_guard && g_guard->magic == STEADY_MAGIC_GUARD)
            t.ai_pid = atomic_load(&g_guard->pid[1]);
        t.mode = atomic_load(&g_cmd->mode);
        t.ai_fault = atomic_load(&g_cmd->ai_fault);
        t.extra_delay_ms = atomic_load(&g_cmd->extra_delay_ms);
        t.ctl_prio = atomic_load(&g_cmd->ctl_prio);
        t.clip = atomic_load(&g_cmd->clip);
        if (ticks % 50 == 0)
            t.hist = &hist;   /* once a second, then start a fresh second */
        int n = steady_telem_json(line, sizeof line, &t);
        if (n > 0)
            broadcast(line, (size_t)n);
        if (ticks % 50 == 0) {
            memset(&hist, 0, sizeof hist);
            compute_max = total_max = 0;
        }
    }
}
