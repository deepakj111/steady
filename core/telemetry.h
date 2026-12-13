/*
 * telemetry.h - one JSON line per 20 ms for the dashboard, plus a latency
 * histogram. steady-tap (QNX) and steady-hostsim (Linux) both use this,
 * so the dashboard cannot tell them apart except by the "origin" field.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_TELEMETRY_H
#define STEADY_TELEMETRY_H

#include <stddef.h>
#include <stdint.h>
#include "../common/steady_shm.h"

#define STEADY_HIST_BINS 100      /* 20 us bins: 0 .. 2 ms (the deadline), last bin = overflow */
#define STEADY_HIST_BIN_NS 20000u

typedef struct {
    uint64_t n;
    uint64_t bins[STEADY_HIST_BINS];
    uint32_t max_ns;
} steady_hist_t;

void steady_hist_add(steady_hist_t *h, uint32_t ns);
uint32_t steady_hist_percentile_ns(const steady_hist_t *h, double p);  /* upper bin edge */

typedef struct {
    const char *origin;           /* "qnx" or "hostsim" */
    int64_t t_ns;
    uint64_t k;
    steady_world_t world;         /* spoon state */
    /* loop */
    uint8_t src, reason;
    float horizon_ms, wflc_hz, err_ai, err_wflc, pred_deg[STEADY_AXES], cmd_deg[STEADY_AXES];
    uint32_t ai_age_samples;
    uint64_t cycles, misses;
    uint32_t wake_p50_ns, wake_p99_ns, wake_max_ns, compute_max_ns, total_max_ns;
    /* AI */
    int ai_alive;
    uint32_t ai_updates, ai_infer_max_ns, ai_model_id, ai_pid;
    /* settings */
    uint32_t mode, ai_fault, extra_delay_ms, ctl_prio, clip;
    /* optional histogram, sent once a second */
    const steady_hist_t *hist;
} steady_telem_t;

int steady_telem_json(char *buf, size_t n, const steady_telem_t *t);
int steady_event_json(char *buf, size_t n, const steady_event_t *e);

#endif
