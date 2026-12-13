/*
 * trust.c - see trust.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "trust.h"
#include "../common/steady_shm.h"
#include <math.h>
#include <string.h>

#define BETA (1.0 / STEADY_TRUST_TAU_STEPS)
#define QMASK (STEADY_TRUST_OFFERS - 1u)
#define MIN_SCORED 8u   /* and at least this many scored forecasts */

void steady_trust_init(steady_trust_t *t)
{
    memset(t, 0, sizeof *t);
    for (int a = 0; a < STEADY_AXES; a++)
        steady_fir_bandpass(&t->fir[a], STEADY_TRUST_FIR_N, 2.0, 14.0, STEADY_DEC_RATE_HZ);
    t->last_offer_t = -1e300;
}

void steady_trust_offer(steady_trust_t *t, double target_k, const float wflc[STEADY_AXES], const float *ai)
{
    if (!(target_k > t->last_offer_t))   /* also refuses NaN */
        return;
    if (t->tail - t->head >= STEADY_TRUST_OFFERS)
        t->head++;   /* full (cannot happen at 500 Hz offers): drop the oldest */
    steady_trust_offer_t *o = &t->q[t->tail & QMASK];
    o->t = target_k;
    for (int a = 0; a < STEADY_AXES; a++) {
        o->wflc[a] = wflc[a];
        o->ai[a] = ai ? ai[a] : 0.0f;
    }
    o->has_ai = ai != NULL;
    t->tail++;
    t->last_offer_t = target_k;
}

void steady_trust_step(steady_trust_t *t, uint64_t dec_k, const double dec[STEADY_AXES])
{
    /* 1. the referee: delayed, zero-phase band-pass of the measured angle */
    double ref[STEADY_AXES];
    for (int a = 0; a < STEADY_AXES; a++)
        ref[a] = steady_fir_step(&t->fir[a], dec[a]);
    const double rt = (double)dec_k - STEADY_TRUST_REF_LAG;   /* the instant ref describes */
    t->j++;
    const int ready = t->j > (uint64_t)STEADY_TRUST_FIR_N;   /* FIR full, and a previous value */

    if (ready) {   /* band power = the error of predicting zero, i.e. of doing nothing */
        double p = 0.0;
        for (int a = 0; a < STEADY_AXES; a++)
            p += ref[a] * ref[a];
        t->ref_pow += BETA * (p - t->ref_pow);
    }

    /* 2. score every offer whose instant lies between the last two referee
     * values, interpolating the referee there */
    double ew = 0.0, ea = 0.0;
    uint32_t nw = 0, na = 0;
    while (t->head != t->tail) {
        const steady_trust_offer_t *o = &t->q[t->head & QMASK];
        if (o->t > rt)
            break;
        t->head++;
        if (!ready || o->t < t->ref_t_prev)
            continue;   /* before the referee was ready: not scored */
        double f = rt > t->ref_t_prev ? (o->t - t->ref_t_prev) / (rt - t->ref_t_prev) : 1.0;
        double dw = 0.0, da = 0.0;
        for (int a = 0; a < STEADY_AXES; a++) {
            double r = t->ref_prev[a] + f * (ref[a] - t->ref_prev[a]);
            dw += (o->wflc[a] - r) * (o->wflc[a] - r);
            da += (o->ai[a] - r) * (o->ai[a] - r);
        }
        if (t->n_wflc == 0)
            t->wflc_first_t = o->t;
        t->wflc_last_t = o->t;
        t->n_wflc++;
        ew += dw;
        nw++;
        if (o->has_ai) {
            if (t->n_ai == 0)
                t->ai_first_t = o->t;
            t->ai_last_t = o->t;
            t->n_ai++;
            ea += da;
            na++;
        } else if (t->n_ai && o->t - t->ai_last_t >= STEADY_TRUST_GAP_SAMPLES) {
            t->n_ai = 0;          /* AI must re-earn trust after a gap */
            t->ai_selected = 0;
            ea = 0.0;
            na = 0;
        }
    }
    if (nw) {   /* one averaging step per referee step, scaled by the time since the last */
        double beta = 1.0 - pow(1.0 - BETA, (double)(t->j - t->last_update_j));
        t->err_wflc = t->n_wflc == nw ? ew / nw : t->err_wflc + beta * (ew / nw - t->err_wflc);
        t->last_update_j = t->j;
    }
    if (na) {   /* the AI's offers can pause: its average steps by its own gap */
        double beta = 1.0 - pow(1.0 - BETA, (double)(t->j - t->last_ai_update_j));
        t->err_ai = t->n_ai == na ? ea / na : t->err_ai + beta * (ea / na - t->err_ai);
        t->last_ai_update_j = t->j;
    }
    for (int a = 0; a < STEADY_AXES; a++)
        t->ref_prev[a] = ref[a];
    t->ref_t_prev = rt;
}

static int warm(uint32_t n, double first, double last)
{
    return n >= MIN_SCORED && last - first >= STEADY_TRUST_WARM_SAMPLES;
}

int steady_trust_wflc_good(const steady_trust_t *t)
{
    return warm(t->n_wflc, t->wflc_first_t, t->wflc_last_t) && t->ref_pow >= STEADY_GATE_START_POW &&
           t->err_wflc < STEADY_GATE_OPEN * t->ref_pow;
}

int steady_trust_gate(steady_trust_t *t, double err)
{
    const double floor_pow = t->gate_open ? STEADY_GATE_MIN_POW : STEADY_GATE_START_POW;
    if (!warm(t->n_wflc, t->wflc_first_t, t->wflc_last_t) || t->ref_pow < floor_pow) {
        t->gate_open = 0;
        return 0;
    }
    double limit = (t->gate_open ? STEADY_GATE_CLOSE : STEADY_GATE_OPEN) * t->ref_pow;
    t->gate_open = err < limit;
    return t->gate_open;
}

int steady_trust_prefers_ai(steady_trust_t *t, int *why)
{
    if (!warm(t->n_ai, t->ai_first_t, t->ai_last_t)) {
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
