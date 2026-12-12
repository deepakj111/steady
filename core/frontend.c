/*
 * frontend.c - see frontend.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "frontend.h"
#include <string.h>

void steady_frontend_init(steady_frontend_t *fe)
{
    memset(fe, 0, sizeof *fe);
    fe->alpha = 2.0 * M_PI * STEADY_LEAK_HZ * STEADY_DT_S;
    for (int a = 0; a < STEADY_AXES; a++)
        steady_biquad_highpass(&fe->hp[a], STEADY_WFLC_HP_HZ, STEADY_DEC_RATE_HZ, M_SQRT1_2);
}

int steady_frontend_push(steady_frontend_t *fe, uint64_t k, const float gyro_dps[STEADY_AXES])
{
    fe->n_in++;
    for (int a = 0; a < STEADY_AXES; a++) {
        fe->theta[a] = (1.0 - fe->alpha) * fe->theta[a] + STEADY_DT_S * (double)gyro_dps[a];
        fe->acc[a] += fe->theta[a];
    }
    fe->nacc++;
    if ((k % STEADY_DECIM) != STEADY_DECIM - 1)
        return 0;
    int full = (fe->nacc == STEADY_DECIM);
    for (int a = 0; a < STEADY_AXES; a++) {
        double d = fe->acc[a] / (double)fe->nacc;
        fe->acc[a] = 0.0;
        if (full) {
            fe->dec[a] = d;
            fe->dec_hp[a] = steady_biquad_step(&fe->hp[a], d);
        }
    }
    fe->nacc = 0;
    if (!full) /* first, partial block after start-up: skip it */
        return 0;
    fe->dec_k = k;
    fe->n_dec++;
    return 1;
}

steady_cplx_t steady_frontend_response(double f_hz)
{
    const double T = STEADY_DT_S, w = 2.0 * M_PI * f_hz * T;
    const double alpha = 2.0 * M_PI * STEADY_LEAK_HZ * T;
    /* sensor: z^-D (1 - z^-1) / T, integrator: T / (1 - (1-alpha) z^-1) */
    steady_cplx_t zd = steady_zpow(w, STEADY_SENSOR_DELAY_SAMPLES);
    steady_cplx_t z1 = steady_zpow(w, 1.0);
    steady_cplx_t num = { 1.0 - z1.re, -z1.im };
    steady_cplx_t den = { 1.0 - (1.0 - alpha) * z1.re, -(1.0 - alpha) * z1.im };
    steady_cplx_t g = steady_cmul(zd, steady_cdiv(num, den));
    /* average of STEADY_DECIM samples */
    steady_cplx_t avg = { 0, 0 };
    for (int m = 0; m < STEADY_DECIM; m++) {
        steady_cplx_t z = steady_zpow(w, m);
        avg.re += z.re / STEADY_DECIM;
        avg.im += z.im / STEADY_DECIM;
    }
    g = steady_cmul(g, avg);
    /* high-pass at the decimated rate */
    steady_biquad_t hp;
    steady_biquad_highpass(&hp, STEADY_WFLC_HP_HZ, STEADY_DEC_RATE_HZ, M_SQRT1_2);
    return steady_cmul(g, steady_biquad_response(&hp, f_hz, STEADY_DEC_RATE_HZ));
}
