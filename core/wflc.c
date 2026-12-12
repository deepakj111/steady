/*
 * wflc.c - see wflc.h.
 *
 * Update (Riviere, Rader and Thakor, 1998), with the frequency step
 * normalised by input power so it behaves the same for a 0.3 deg tremor
 * and a 6 deg one:
 *   x_r = sin(r*phi), x_{M+r} = cos(r*phi)
 *   e   = s - (w . x + bias)
 *   w0 += 2 mu0 e sum_r r (w_r x_{M+r} - w_{M+r} x_r) / (pow + eps)
 *   w  += 2 mu e x
 *   phi += w0
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "wflc.h"
#include "filters.h"
#include "frontend.h"
#include <string.h>

#define WFLC_F_MIN_HZ 3.0
#define WFLC_F_MAX_HZ 13.0
#define WFLC_EPS_POW  0.01     /* deg^2: below this, freq adaptation slows */
#define WFLC_MAX_GAIN 3.0

static void refresh_correction(steady_wflc_t *f)
{
    double f0 = steady_wflc_freq_hz(f);
    for (int r = 0; r < STEADY_WFLC_M; r++) {
        steady_cplx_t g = steady_frontend_response(f0 * (r + 1));
        double mag = sqrt(g.re * g.re + g.im * g.im);
        double inv = mag > 1e-6 ? 1.0 / mag : WFLC_MAX_GAIN;
        f->inv_mag[r] = inv > WFLC_MAX_GAIN ? WFLC_MAX_GAIN : inv;
        f->phase_corr[r] = atan2(g.im, g.re);
    }
}

void steady_wflc_init(steady_wflc_t *f, double fs_hz, double f_init_hz)
{
    memset(f, 0, sizeof *f);
    f->fs = fs_hz;
    f->w0 = 2.0 * M_PI * f_init_hz / fs_hz;
    f->w0_min = 2.0 * M_PI * WFLC_F_MIN_HZ / fs_hz;
    f->w0_max = 2.0 * M_PI * WFLC_F_MAX_HZ / fs_hz;
    f->mu = 0.025;
    f->mu0 = 0.00025;
    f->mub = 0.002;
    f->pow = 0.0;
    refresh_correction(f);
}

double steady_wflc_update(steady_wflc_t *f, double s)
{
    double x[2 * STEADY_WFLC_M];
    double phi = f->phase_next;
    for (int r = 0; r < STEADY_WFLC_M; r++) {
        x[r] = sin((r + 1) * phi);
        x[STEADY_WFLC_M + r] = cos((r + 1) * phi);
    }
    double y = f->bias;
    for (int i = 0; i < 2 * STEADY_WFLC_M; i++)
        y += f->w[i] * x[i];
    double e = s - y;

    f->pow += 0.01 * (s * s - f->pow);

    double acc = 0.0;
    for (int r = 0; r < STEADY_WFLC_M; r++)
        acc += (r + 1) * (f->w[r] * x[STEADY_WFLC_M + r] - f->w[STEADY_WFLC_M + r] * x[r]);
    f->w0 += 2.0 * f->mu0 * e * acc / (f->pow + WFLC_EPS_POW);
    f->w0 = steady_clampd(f->w0, f->w0_min, f->w0_max);

    for (int i = 0; i < 2 * STEADY_WFLC_M; i++)
        f->w[i] += 2.0 * f->mu * e * x[i];
    f->bias += 2.0 * f->mub * e;

    f->phase_last = phi;
    f->phase_next = fmod(phi + f->w0, 2.0 * M_PI);
    f->n++;
    if ((f->n & 7u) == 0u)   /* frequency drifts slowly: refresh every 8 updates */
        refresh_correction(f);
    return e;
}

double steady_wflc_freq_hz(const steady_wflc_t *f)
{
    return f->w0 * f->fs / (2.0 * M_PI);
}

double steady_wflc_amp_deg(const steady_wflc_t *f)
{
    return hypot(f->w[0], f->w[STEADY_WFLC_M]) * f->inv_mag[0];
}

double steady_wflc_predict(const steady_wflc_t *f, double delta_s)
{
    double phi = f->phase_last + f->w0 * delta_s * f->fs;
    double out = 0.0;
    for (int r = 0; r < STEADY_WFLC_M; r++) {
        double ws = f->w[r], wc = f->w[STEADY_WFLC_M + r];
        double amp = hypot(ws, wc) * f->inv_mag[r];
        double ph = atan2(wc, ws);   /* ws sin x + wc cos x = amp sin(x + ph) */
        out += amp * sin((r + 1) * phi + ph - f->phase_corr[r]);
    }
    return out;
}
