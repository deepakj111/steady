/*
 * trust.c - see trust.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "trust.h"
#include "../common/steady_shm.h"
#include <string.h>

#define BETA (1.0 / 64.0)

void steady_trust_init(steady_trust_t *t)
{
    memset(t, 0, sizeof *t);
    for (int a = 0; a < STEADY_AXES; a++)
        steady_fir_bandpass(&t->fir[a], STEADY_TRUST_FIR_N, 2.0, 14.0, STEADY_DEC_RATE_HZ);
}

void steady_trust_step(steady_trust_t *t, const double dec[STEADY_AXES],
                       const float wflc_pred[STEADY_AXES], const float *ai_pred)
{
    /* 1. file today's forecasts under the step whose referee value matches */
    unsigned put = (unsigned)((t->j + STEADY_TRUST_AHEAD + STEADY_TRUST_D) % STEADY_TRUST_RING);
    for (int a = 0; a < STEADY_AXES; a++) {
        t->p_wflc[put][a] = wflc_pred[a];
        t->p_ai[put][a] = ai_pred ? ai_pred[a] : 0.0f;
    }
    t->has_wflc[put] = 1;
    t->has_ai[put] = ai_pred != NULL;

    /* 2. referee value for this step (delayed, zero-phase band-pass) */
    double ref[STEADY_AXES];
    for (int a = 0; a < STEADY_AXES; a++)
        ref[a] = steady_fir_step(&t->fir[a], dec[a]);

    /* 3. score the forecasts that targeted this instant */
    unsigned get = (unsigned)(t->j % STEADY_TRUST_RING);
    if (t->j >= (uint64_t)(STEADY_TRUST_FIR_N + STEADY_TRUST_AHEAD)) {
        double p = 0.0, ew = 0.0, ea = 0.0;
        for (int a = 0; a < STEADY_AXES; a++) {
            p += ref[a] * ref[a];
            double dw = t->p_wflc[get][a] - ref[a];
            double da = t->p_ai[get][a] - ref[a];
            ew += dw * dw;
            ea += da * da;
        }
        t->ref_pow += BETA * (p - t->ref_pow);
        if (t->has_wflc[get]) {
            t->err_wflc += BETA * (ew - t->err_wflc);
            t->n_wflc++;
        }
        if (t->has_ai[get]) {
            t->err_ai = t->n_ai == 0 ? ea : t->err_ai + BETA * (ea - t->err_ai);
            t->n_ai++;
            t->ai_gap = 0;
        } else if (++t->ai_gap >= STEADY_TRUST_GAP_RESET) {
            t->n_ai = 0;          /* AI must re-earn trust after a gap */
            t->ai_selected = 0;
        }
    }
    t->has_wflc[get] = t->has_ai[get] = 0;
    t->j++;
}

int steady_trust_gate(steady_trust_t *t, double err)
{
    if (t->n_wflc < STEADY_TRUST_WARM || t->ref_pow < STEADY_GATE_MIN_POW) {
        t->gate_open = 0;
        return 0;
    }
    double limit = (t->gate_open ? STEADY_GATE_CLOSE : STEADY_GATE_OPEN) * t->ref_pow;
    t->gate_open = err < limit;
    return t->gate_open;
}

int steady_trust_prefers_ai(steady_trust_t *t, int *why)
{
    if (t->n_ai < STEADY_TRUST_WARM) {
        t->ai_selected = 0;
        if (why)
            *why = STEADY_WHY_AI_WARMUP;
        return 0;
    }
    double limit = t->ai_selected ? 1.10 : 0.90;
    t->ai_selected = t->err_ai < limit * t->err_wflc;
    if (why)
        *why = t->ai_selected ? STEADY_WHY_OK : STEADY_WHY_AI_WORSE;
    return t->ai_selected;
}
