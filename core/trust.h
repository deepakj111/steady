/*
 * trust.h - decides, from evidence, whether the AI has earned control.
 *
 * The referee scores exactly the forecasts that can reach the servo. Each
 * time the actuator latches a command, the loop "offers" what both
 * predictors said the true tremor would be at that command's own target
 * instant (the actuator-aware horizon, plus the AI's age): the AI's
 * forecast and the WFLC's, whichever of them was used. Each offer waits
 * until a DELAYED, LINEAR-PHASE band-pass of the measured angle reaches its
 * instant, and is scored there. Because a linear-phase FIR only delays the
 * signal (no phase distortion), it is a fair referee for both. So an AI that
 * is accurate at one horizon and wrong at the horizon actually used cannot
 * hide: it is scored where it acts. Mean-square errors are averaged over
 * about half a second.
 *
 * The AI is preferred only when its error is clearly lower (hysteresis),
 * and after any gap in its output it must re-earn trust from scratch.
 *
 * Do-no-harm gate: the referee also knows the power of the tremor band
 * itself, which is the error of predicting zero, i.e. of doing nothing.
 * Steady cancels only while the chosen predictor's recent error is well
 * below that (enter at 50%, leave at 70%), and only on a tremor big enough
 * to matter (starts above 0.1 deg rms, stops below 0.05). Intended
 * movements that leak into the tremor band, or a healthy hand, therefore
 * get left alone.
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
/* The referee's value at the step stamped dec_k describes the truth at
 * dec_k - REF_LAG samples: sensor delay (1) + decimation averaging (1.5)
 * + the FIR's own delay (D steps of 4 samples). */
#define STEADY_TRUST_REF_LAG    (STEADY_SENSOR_DELAY_SAMPLES + (STEADY_DECIM - 1) / 2.0 + \
                                 (double)STEADY_DECIM * STEADY_TRUST_D)
#define STEADY_TRUST_OFFERS     256     /* forecasts waiting for their instant (power of two) */
#define STEADY_TRUST_TAU_STEPS  64.0    /* error averaging time constant: 64 steps = 0.5 s */
#define STEADY_TRUST_WARM_SAMPLES 256   /* 0.5 s of scored forecasts before a predictor counts */
#define STEADY_TRUST_GAP_SAMPLES  32    /* 64 ms without an AI forecast resets its record */
#ifndef STEADY_GATE_OPEN
#define STEADY_GATE_OPEN        0.50    /* act if predictor error < 50% of band power */
#endif
#ifndef STEADY_GATE_CLOSE
#define STEADY_GATE_CLOSE       0.70    /* stop acting above 70% */
#endif
#define STEADY_GATE_MIN_POW     0.0025  /* deg^2: below ~0.05 deg rms there is nothing to cancel */
#define STEADY_GATE_START_POW   0.01    /* deg^2: and the gate only opens above 0.1 deg rms
                                         * (hysteresis: a brief burst of near-nothing must not
                                         * switch cancelling on) */

typedef struct {
    double t;                           /* target instant, in 500 Hz samples */
    float wflc[STEADY_AXES];
    float ai[STEADY_AXES];
    uint8_t has_ai;
} steady_trust_offer_t;

typedef struct {
    steady_fir_t fir[STEADY_AXES];
    steady_trust_offer_t q[STEADY_TRUST_OFFERS];
    uint32_t head, tail;                /* queue of offers, oldest at head */
    double last_offer_t;
    uint64_t j;                         /* decimated steps seen */
    double ref_prev[STEADY_AXES], ref_t_prev;
    uint64_t last_update_j;      /* last referee step that updated err_wflc */
    uint64_t last_ai_update_j;   /* ... and err_ai: each average steps by its own gap */
    double err_ai, err_wflc, ref_pow;
    double ai_first_t, ai_last_t, wflc_first_t, wflc_last_t;
    uint32_t n_ai, n_wflc;              /* offers scored since the record (re)started */
    int ai_selected;
    int gate_open;
} steady_trust_t;

void steady_trust_init(steady_trust_t *t);

/* A forecast that can reach the servo: what the WFLC and (if it had a valid
 * one) the AI predicted for the true tremor at sample target_k. Offers must
 * come in increasing target order; an out-of-order one is ignored. */
void steady_trust_offer(steady_trust_t *t, double target_k, const float wflc[STEADY_AXES],
                        const float *ai);

/* One decimated step: dec is the decimated angle stamped dec_k. Updates the
 * referee and scores every offer whose instant it has now passed. */
void steady_trust_step(steady_trust_t *t, uint64_t dec_k, const double dec[STEADY_AXES]);

/* 1 if the AI should lead now. Applies hysteresis and updates ai_selected. */
int steady_trust_prefers_ai(steady_trust_t *t, int *why);

/* Do-no-harm gate for the predictor that leads (err = its recent error).
 * Returns 1 if cancelling is expected to beat doing nothing. */
/* The WFLC has earned a good record (warm, and good enough to act on alone):
 * a fit witness for the same-cycle check on the AI. */
int steady_trust_wflc_good(const steady_trust_t *t);
int steady_trust_gate(steady_trust_t *t, double err);

#endif
