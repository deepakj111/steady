/*
 * ctl.h - the control law, as a pure function of its inputs and state.
 * steady-ctl (QNX) calls it once per sample inside its real-time loop; the
 * host simulator and the tests call the very same code.
 *
 * Per sample k:
 *   1. front end (integrate, decimate, band-split); WFLC update at 125 Hz;
 *   2. the trust referee scores both predictors (trust.h);
 *   3. horizon = time until the actuator's next frame latch + half a frame
 *      + its mechanical lag at the tracked tremor frequency;
 *   4. choose the predictor: the AI only if its output is valid, fresh,
 *      in range, not frozen AND its measured error beats the WFLC's;
 *      then the do-no-harm gate: act only if that predictor's recent error
 *      is well below the tremor band's own power (the cost of doing nothing);
 *   5. command = -(predicted tremor at the horizon), lag-gain compensated,
 *      clamped and slew-limited; any NaN => safe state (centre).
 *
 * Nothing here allocates, blocks, prints or reads a clock.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_CTL_H
#define STEADY_CTL_H

#include <stdint.h>
#include "frontend.h"
#include "wflc.h"
#include "trust.h"
#include "../common/steady_shm.h"

#define STEADY_MAX_EXTRA_DELAY_SAMPLES 25   /* 50 ms */
#define STEADY_CTL_WARMUP_SAMPLES 400       /* 0.8 s before cancelling */

/* What the loop could read from the AI slot this cycle. */
typedef struct {
    int present;                 /* slot mapped and read consistently */
    uint64_t base_k;
    uint32_t updates;
    uint32_t n_h;
    float h_ms[STEADY_AI_NH];
    float pred_deg[STEADY_AXES][STEADY_AI_NH];
    uint32_t writer;             /* pid that wrote the slot (QNX build only) */
} steady_ai_view_t;

/* What the loop knows about the actuator (from servo-sim). */
typedef struct {
    int frame_samples;
    float tau_ms;
} steady_act_info_t;

typedef double (*steady_oracle_fn)(void *user, int axis, double k_target);

typedef struct {
    int mode;                    /* enum steady_mode */
    int extra_delay_samples;     /* uncompensated delay, for the sweep demo */
    steady_oracle_fn oracle;     /* host simulator only */
    void *oracle_user;
} steady_ctl_settings_t;

typedef struct {
    float cmd_deg[STEADY_AXES];
    float pred_deg[STEADY_AXES];
    float horizon_ms;
    float wflc_hz;
    float err_ai, err_wflc;
    uint32_t ai_age_samples;
    uint8_t src, reason, changed;
} steady_ctl_out_t;

typedef struct {
    steady_frontend_t fe;
    steady_wflc_t wflc[STEADY_AXES];
    steady_trust_t trust;
    float last_ai[STEADY_AXES][STEADY_AI_NH];
    uint32_t last_ai_updates;
    int frozen_count;
    double dis, wflc_pow;   /* the same-cycle witness: AI-WFLC disagreement, WFLC swing */
    int dis_hold;           /* cycles the AI stays out after disagreeing */
    float last_cmd[STEADY_AXES];
    float delay_ring[STEADY_MAX_EXTRA_DELAY_SAMPLES + 1][STEADY_AXES];
    int delay_pos;
    uint8_t src, reason;
    uint64_t n;
} steady_ctl_t;

void steady_ctl_init(steady_ctl_t *c);

/* Validate the AI view. Returns STEADY_WHY_OK or the reason it is unusable. */
int steady_ai_view_check(const steady_ai_view_t *v, uint64_t k_now);

/* AI prediction offset_ms after its base sample, interpolated. 0 = ok. */
int steady_ai_view_at(const steady_ai_view_t *v, double offset_ms, float out[STEADY_AXES]);

void steady_ctl_step(steady_ctl_t *c, uint64_t k, const float gyro_dps[STEADY_AXES],
                     const steady_ai_view_t *ai, const steady_act_info_t *act,
                     const steady_ctl_settings_t *set, steady_ctl_out_t *out);

const char *steady_src_name(int src);
const char *steady_reason_name(int reason);

#endif
