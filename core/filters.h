/*
 * filters.h - small, allocation-free signal-processing blocks.
 * Portable C11: built with gcc for host tests and with qcc for QNX.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_FILTERS_H
#define STEADY_FILTERS_H

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_SQRT1_2
#define M_SQRT1_2 0.70710678118654752440
#endif

typedef struct { double re, im; } steady_cplx_t;

static inline steady_cplx_t steady_cmul(steady_cplx_t a, steady_cplx_t b)
{
    steady_cplx_t r = { a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re };
    return r;
}

static inline steady_cplx_t steady_cdiv(steady_cplx_t a, steady_cplx_t b)
{
    double d = b.re * b.re + b.im * b.im;
    steady_cplx_t r = { (a.re * b.re + a.im * b.im) / d, (a.im * b.re - a.re * b.im) / d };
    return r;
}

/* e^{-j*w*n} */
static inline steady_cplx_t steady_zpow(double w, double n)
{
    steady_cplx_t r = { cos(w * n), -sin(w * n) };
    return r;
}

static inline float steady_clampf(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline double steady_clampd(double x, double lo, double hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

/* ---- second-order section (RBJ cookbook, Butterworth when q = 1/sqrt(2)) ---- */
typedef struct {
    double b0, b1, b2, a1, a2;
    double z1, z2;
} steady_biquad_t;

void steady_biquad_lowpass(steady_biquad_t *f, double fc_hz, double fs_hz, double q);
void steady_biquad_highpass(steady_biquad_t *f, double fc_hz, double fs_hz, double q);
void steady_biquad_reset(steady_biquad_t *f);

static inline double steady_biquad_step(steady_biquad_t *f, double x)
{
    double y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

/* Complex response at frequency f_hz for a filter running at fs_hz. */
steady_cplx_t steady_biquad_response(const steady_biquad_t *f, double f_hz, double fs_hz);

/* ---- linear-phase FIR band-pass (windowed sinc, Hamming) ---- */
#define STEADY_FIR_MAX 129

typedef struct {
    int n;                       /* odd number of taps; delay = (n-1)/2 samples */
    double h[STEADY_FIR_MAX];
    double buf[STEADY_FIR_MAX];
    int pos;
} steady_fir_t;

int steady_fir_bandpass(steady_fir_t *f, int n, double f1_hz, double f2_hz, double fs_hz);
double steady_fir_step(steady_fir_t *f, double x);
void steady_fir_reset(steady_fir_t *f);

#endif /* STEADY_FILTERS_H */
