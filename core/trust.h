/*
 * trust.h - decides, from evidence, whether the AI has earned control.
 *
 * Each 125 Hz step, both predictors forecast the true tremor 27 ms ahead.
 * Those forecasts are kept until a DELAYED, LINEAR-PHASE band-pass of the
 * measured angle reaches the same instant. Because a linear-phase FIR only
 * delays the signal (no phase distortion), it is a fair referee for both.
 * Mean-square errors are averaged over about half a second.
 *
 * The AI is preferred only when its error is clearly lower (hysteresis),
 * and after any gap in its output it must re-earn trust from scratch.
 *
 * Do-no-harm gate: the referee also knows the power of the tremor band
 * itself, which is the error of predicting zero, i.e. of doing nothing.
 * Steady cancels only while the chosen predictor's recent error is well
 * below that (enter at 50%, leave at 70%). Intended movements that leak
 * into the tremor band, or a healthy hand, therefore get left alone.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_TRUST_H
#define STEADY_TRUST_H

#include <stdint.h>
#include "filters.h"
#include "../common/steady_config.h"

#define STEADY_TRUST_FIR_N      81      /* 0.64 s, linear phase */
#define STEADY_TRUST_D          40      /* FIR delay in decimated steps */
#define STEADY_TRUST_AHEAD      4       /* forecast lead in decimated steps */
#define STEADY_TRUST_RING       64
/* Forecast target, in 500 Hz samples after the step's stamp. The decimated
 * angle lags the truth by sensor delay (1) + averaging (1.5) samples, so a
 * target of 4*AHEAD - 2.5 lands exactly where the referee will look. */
#define STEADY_TRUST_EVAL_SAMPLES (4.0 * STEADY_TRUST_AHEAD - 2.5)
#define STEADY_TRUST_WARM       64      /* AI evaluations needed before it can lead */
#define STEADY_TRUST_GAP_RESET  8       /* missing AI forecasts that reset its record */
#ifndef STEADY_GATE_OPEN
#define STEADY_GATE_OPEN        0.50    /* act if predictor error < 50% of band power */
#endif
#ifndef STEADY_GATE_CLOSE
#define STEADY_GATE_CLOSE       0.70    /* stop acting above 70% */
#endif
#define STEADY_GATE_MIN_POW     0.0025  /* deg^2: below ~0.05 deg rms there is nothing to cancel */

typedef struct {
    steady_fir_t fir[STEADY_AXES];
    float p_ai[STEADY_TRUST_RING][STEADY_AXES];
    float p_wflc[STEADY_TRUST_RING][STEADY_AXES];
    uint8_t has_ai[STEADY_TRUST_RING];
    uint8_t has_wflc[STEADY_TRUST_RING];
    uint64_t j;
    double err_ai, err_wflc, ref_pow;
    uint32_t n_ai, n_wflc, ai_gap;
    int ai_selected;
    int gate_open;
} steady_trust_t;

void steady_trust_init(steady_trust_t *t);

/* One decimated step: dec = decimated angle; forecasts for the eval target.
 * ai_pred may be NULL when the AI had nothing valid. */
void steady_trust_step(steady_trust_t *t, const double dec[STEADY_AXES],
                       const float wflc_pred[STEADY_AXES], const float *ai_pred);

/* 1 if the AI should lead now. Applies hysteresis and updates ai_selected. */
int steady_trust_prefers_ai(steady_trust_t *t, int *why);

/* Do-no-harm gate for the predictor that leads (err = its recent error).
 * Returns 1 if cancelling is expected to beat doing nothing. */
int steady_trust_gate(steady_trust_t *t, double err);

#endif
