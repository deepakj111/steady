/*
 * steady-cmd - operator settings for the running demo. Writes /steady_cmd,
 * which is root-owned with mode 0644: anyone may read it, only root may
 * change it. Every change is posted to the event list.
 *
 *   steady-cmd status
 *   steady-cmd pid ctl|ai             pid of the running process (0 if none)
 *   steady-cmd profile hobby|digital
 *   steady-cmd clip N
 *   steady-cmd delay MS               uncompensated delay in steady-ctl, 0..50
 *   steady-cmd mode auto|none|wflc|ai|nopred
 *   steady-cmd ai normal|wild|frozen|late|nan|hog|invert
 *   steady-cmd prio N                 steady-ctl's own priority, 1..100 (the demo lowers it)
 *   steady-cmd reset                  reset spill counters
 *   steady-cmd record start NAME | record stop
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../lib/steady_qnx.h"
#include "../../common/steady_shm.h"
#include "../../common/steady_sync.h"

static const char *const MODES[] = { "auto", "none", "wflc", "ai", "nopred" };
static const char *const FAULTS[] = { "normal", "wild", "frozen", "late", "nan", "hog", "invert" };
static const char *const PROFILES[] = { "hobby", "digital" };

static int lookup(const char *s, const char *const *names, int n)
{
    for (int i = 0; s && i < n; i++)
        if (strcmp(s, names[i]) == 0)
            return i;
    return -1;
}

static int usage(void)
{
    fprintf(stderr, "usage: steady-cmd status | pid ctl|ai | profile hobby|digital | clip N | delay MS |\n"
                    "       mode auto|none|wflc|ai|nopred | ai normal|wild|frozen|late|nan|hog|invert |\n"
                    "       prio N | reset | record start NAME | record stop\n");
    return 2;
}

static int status(void)
{
    const steady_world_t *w = steady_shm_map(STEADY_SHM_WORLD, sizeof *w, 0, 0, 0);
    const steady_log_ring_t *lg = steady_shm_map(STEADY_SHM_LOG, sizeof *lg, 0, 0, 0);
    const steady_cmd_t *c = steady_shm_map(STEADY_SHM_CMD, sizeof *c, 0, 0, 0);
    if (!w || !lg || !c) {
        perror("steady-cmd: shm (is the demo running?)");
        return 1;
    }
    steady_world_t s;
    int ok = 0;
    for (int i = 0; i < 100 && !ok; i++)
        ok = steady_seq_read(w, &s, sizeof s, (_Atomic uint32_t *)&w->seq);
    if (!ok)
        return 1;
    uint64_t wi = atomic_load(&lg->write_index);
    steady_cycle_t r;
    memset(&r, 0, sizeof r);
    if (wi)
        memcpy(&r, &lg->r[(wi - 1) % STEADY_LOG_RING], sizeof r);
    printf("clip %s | actuator %s | %s\n", s.clip_label, s.profile ? "digital" : "hobby",
           s.safe_state ? "SAFE STATE (centred)" : "cancelling");
    printf("tremor removed %.0f%% since reset (last 4 s: %.0f%%, rms %.2f deg -> %.2f deg)\n",
           100.0 * s.reduction_total, 100.0 * s.reduction, s.rms_tremor_deg, s.rms_residual_deg);
    printf("spills: plain %u, steady %u in %.1f min\n", s.spills_plain, s.spills_steady, s.minutes);
    printf("loop: predictor src %u reason %u, horizon %.1f ms, tremor %.1f Hz, prio %u\n", r.src, r.reason,
           r.horizon_ms, r.wflc_hz, r.prio);
    printf("cycles %llu, missed %llu, watchdog trips %u, late commands %u\n",
           (unsigned long long)atomic_load(&lg->cycles), (unsigned long long)atomic_load(&lg->misses),
           s.watchdog_trips, s.late_cmds);
    printf("settings: mode %s, ai %s, delay %u ms\n", MODES[atomic_load(&c->mode) % 5],
           FAULTS[atomic_load(&c->ai_fault) % 6], atomic_load(&c->extra_delay_ms));
    return 0;
}

/* Pids come from steady-guard only: never from the AI's slot (the AI writes
 * that itself and could name any process) nor from a record a dead loop
 * left behind. The answer is fed to kill -9, so 0 (not running, restart
 * pending) prints nothing and fails: `kill -9 0` would hit our own group. */
static int print_pid(const char *who)
{
    int i = who && !strcmp(who, "ctl") ? 0 : who && !strcmp(who, "ai") ? 1 : -1;
    if (i < 0)
        return usage();
    const steady_guard_info_t *g = steady_shm_map(STEADY_SHM_GUARD, sizeof *g, 0, 0, 0);
    uint32_t pid = g && g->magic == STEADY_MAGIC_GUARD ? atomic_load(&g->pid[i]) : 0u;
    if (pid == 0) {
        fprintf(stderr, "steady-cmd: %s is not running (or is being restarted)\n", who);
        return 1;
    }
    printf("%u\n", pid);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return usage();
    const char *what = argv[1], *arg = argc > 2 ? argv[2] : NULL;
    if (strcmp(what, "status") == 0)
        return status();
    if (strcmp(what, "pid") == 0)
        return print_pid(arg);

    steady_cmd_t *c = steady_shm_map(STEADY_SHM_CMD, sizeof *c, 0, 1, 0);
    if (!c) {
        fprintf(stderr, "steady-cmd: cannot open %s for writing: %s%s\n", STEADY_SHM_CMD, strerror(errno),
                errno == EACCES ? " (settings are root-only)" : "");
        return 1;
    }
    steady_events_t *ev = steady_shm_map(STEADY_SHM_EVENTS, sizeof *ev, 0, 1, 0);
    char msg[48];
    int v;
    if (!strcmp(what, "profile") && (v = lookup(arg, PROFILES, 2)) >= 0) {
        atomic_store(&c->profile, (uint32_t)v);
        snprintf(msg, sizeof msg, "actuator profile %s", arg);
    } else if (!strcmp(what, "clip") && arg) {
        atomic_store(&c->clip, (uint32_t)atoi(arg));
        snprintf(msg, sizeof msg, "clip %d", atoi(arg));
    } else if (!strcmp(what, "delay") && arg) {
        v = atoi(arg);
        v = v < 0 ? 0 : v > 50 ? 50 : v;
        atomic_store(&c->extra_delay_ms, (uint32_t)v);
        snprintf(msg, sizeof msg, "uncompensated delay %d ms", v);
    } else if (!strcmp(what, "mode") && (v = lookup(arg, MODES, 5)) >= 0) {
        atomic_store(&c->mode, (uint32_t)v);
        snprintf(msg, sizeof msg, "predictor mode %s", arg);
    } else if (!strcmp(what, "ai") && (v = lookup(arg, FAULTS, 7)) >= 0) {
        atomic_store(&c->ai_fault, (uint32_t)v);
        snprintf(msg, sizeof msg, "AI fault mode %s", arg);
    } else if (!strcmp(what, "prio") && arg && (v = atoi(arg)) >= 1 && v <= STEADY_PRIO_CTL_MAX) {
        atomic_store(&c->ctl_prio, (uint32_t)v);
        snprintf(msg, sizeof msg, "steady-ctl priority %d", v);
    } else if (!strcmp(what, "reset")) {
        atomic_fetch_add(&c->reset_counters, 1u);
        snprintf(msg, sizeof msg, "counters reset");
    } else if (!strcmp(what, "record") && arg && !strcmp(arg, "start")) {
        memset(c->record_name, 0, sizeof c->record_name);
        if (argc > 3)
            strncpy(c->record_name, argv[3], sizeof c->record_name - 1);
        atomic_store(&c->record, 1u);
        snprintf(msg, sizeof msg, "recording %.30s", c->record_name);
    } else if (!strcmp(what, "record") && arg && !strcmp(arg, "stop")) {
        atomic_store(&c->record, 0u);
        snprintf(msg, sizeof msg, "recording stopped");
    } else {
        return usage();
    }
    atomic_fetch_add(&c->gen, 1u);
    steady_event_post(ev, STEADY_ROLE_TAP, STEADY_EV_SETTING, 0, 0, steady_now_ns(), 0, msg);
    printf("%s\n", msg);
    return 0;
}
