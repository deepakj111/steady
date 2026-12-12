/*
 * filters.c - see filters.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "filters.h"
#include <string.h>

static void biquad_common(steady_biquad_t *f, double b0, double b1, double b2,
                          double a0, double a1, double a2)
{
    f->b0 = b0 / a0;
    f->b1 = b1 / a0;
    f->b2 = b2 / a0;
    f->a1 = a1 / a0;
    f->a2 = a2 / a0;
    f->z1 = f->z2 = 0.0;
}

void steady_biquad_lowpass(steady_biquad_t *f, double fc_hz, double fs_hz, double q)
{
    double w0 = 2.0 * M_PI * fc_hz / fs_hz;
    double c = cos(w0), alpha = sin(w0) / (2.0 * q);
    biquad_common(f, (1.0 - c) / 2.0, 1.0 - c, (1.0 - c) / 2.0,
                  1.0 + alpha, -2.0 * c, 1.0 - alpha);
}

void steady_biquad_highpass(steady_biquad_t *f, double fc_hz, double fs_hz, double q)
{
    double w0 = 2.0 * M_PI * fc_hz / fs_hz;
    double c = cos(w0), alpha = sin(w0) / (2.0 * q);
    biquad_common(f, (1.0 + c) / 2.0, -(1.0 + c), (1.0 + c) / 2.0,
                  1.0 + alpha, -2.0 * c, 1.0 - alpha);
}

void steady_biquad_reset(steady_biquad_t *f)
{
    f->z1 = f->z2 = 0.0;
}

steady_cplx_t steady_biquad_response(const steady_biquad_t *f, double f_hz, double fs_hz)
{
    double w = 2.0 * M_PI * f_hz / fs_hz;
    steady_cplx_t z1 = steady_zpow(w, 1.0), z2 = steady_zpow(w, 2.0);
    steady_cplx_t num = { f->b0 + f->b1 * z1.re + f->b2 * z2.re,
                          f->b1 * z1.im + f->b2 * z2.im };
    steady_cplx_t den = { 1.0 + f->a1 * z1.re + f->a2 * z2.re,
                          f->a1 * z1.im + f->a2 * z2.im };
    return steady_cdiv(num, den);
}

static double sinc(double x)
{
    if (fabs(x) < 1e-12)
        return 1.0;
    return sin(M_PI * x) / (M_PI * x);
}

int steady_fir_bandpass(steady_fir_t *f, int n, double f1_hz, double f2_hz, double fs_hz)
{
    if (n < 3 || n > STEADY_FIR_MAX || (n % 2) == 0)
        return -1;
    memset(f, 0, sizeof *f);
    f->n = n;
    double m = (n - 1) / 2.0, a = f1_hz / fs_hz, b = f2_hz / fs_hz;
    for (int i = 0; i < n; i++) {
        double t = i - m;
        double w = 0.54 - 0.46 * cos(2.0 * M_PI * i / (n - 1));
        f->h[i] = w * (2.0 * b * sinc(2.0 * b * t) - 2.0 * a * sinc(2.0 * a * t));
    }
    /* unit gain at the geometric centre of the band */
    double fc = sqrt(f1_hz * f2_hz), wc = 2.0 * M_PI * fc / fs_hz, re = 0, im = 0;
    for (int i = 0; i < n; i++) {
        re += f->h[i] * cos(wc * i);
        im -= f->h[i] * sin(wc * i);
    }
    double g = sqrt(re * re + im * im);
    if (g > 0)
        for (int i = 0; i < n; i++)
            f->h[i] /= g;
    return 0;
}

void steady_fir_reset(steady_fir_t *f)
{
    memset(f->buf, 0, sizeof f->buf);
    f->pos = 0;
}

double steady_fir_step(steady_fir_t *f, double x)
{
    f->buf[f->pos] = x;
    double y = 0.0;
    int idx = f->pos;
    for (int i = 0; i < f->n; i++) { /* fixed bound: n taps */
        y += f->h[i] * f->buf[idx];
        idx = (idx == 0) ? f->n - 1 : idx - 1;
    }
    f->pos = (f->pos + 1) % f->n;
    return y;
}
