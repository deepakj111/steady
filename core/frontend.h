/*
 * frontend.h - turns gyro rate into the signals the predictors use.
 *
 *   gyro (deg/s, 500 Hz)
 *     -> leaky integrator (0.2 Hz)            = angle estimate, drift removed
 *     -> average of 4, stamped at k%4 == 3    = 125 Hz angle  (AI input)
 *     -> 2nd-order Butterworth high-pass 1.5 Hz = tremor band  (WFLC input)
 *
 * steady-ctl and steady-ai each run their own copy; because decimation is
 * aligned to the global sample index, both produce the same stream. Not
 * quite after a skipped sample: the loop feeds zero rate for it while the AI
 * reads the ring, so the two differ slightly for under a second (the AI's
 * 20 ms error rises from about 3% to 7%; the referee scores what results).
 *
 * Every causal filter shifts phase. steady_frontend_response() returns the
 * exact complex response from the TRUE hand angle to the WFLC input, so the
 * WFLC can undo the shift at the frequency it is tracking (see wflc.c).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_FRONTEND_H
#define STEADY_FRONTEND_H

#include <stdint.h>
#include "filters.h"
#include "../common/steady_config.h"

#define STEADY_LEAK_HZ    0.2
#define STEADY_WFLC_HP_HZ 1.5

typedef struct {
    double alpha;                      /* leak per sample */
    double theta[STEADY_AXES];         /* leaky-integrated angle, deg */
    double acc[STEADY_AXES];
    int nacc;
    steady_biquad_t hp[STEADY_AXES];
    /* latest decimated outputs */
    double dec[STEADY_AXES];           /* 125 Hz angle */
    double dec_hp[STEADY_AXES];        /* 125 Hz tremor band */
    uint64_t dec_k;                    /* sample index of the latest output */
    uint64_t n_dec;
    uint64_t n_in;
} steady_frontend_t;

void steady_frontend_init(steady_frontend_t *fe);

/* Push sample k. Returns 1 when a new decimated output is ready. */
int steady_frontend_push(steady_frontend_t *fe, uint64_t k, const float gyro_dps[STEADY_AXES]);

/* Complex response, true angle -> decimated high-passed output, at f_hz. */
steady_cplx_t steady_frontend_response(double f_hz);

#endif
