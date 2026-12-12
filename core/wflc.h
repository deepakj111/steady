/*
 * wflc.h - weighted-frequency Fourier linear combiner (Riviere et al.),
 * the classic tremor tracker, used as Steady's deterministic fallback.
 *
 * It models the tremor band as a sinusoid of slowly drifting frequency and
 * amplitude, so it can predict ahead by advancing the phase. It uses no
 * memory after init and has a fixed, tiny cost per sample.
 *
 * Steady's addition: the prediction is corrected by the front end's exact
 * frequency response at the tracked frequency, removing the phase lead of
 * the high-pass filter and the lag of the sensor and decimator.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_WFLC_H
#define STEADY_WFLC_H

#include <stdint.h>

#define STEADY_WFLC_M 1            /* fundamental only: harmonics invite sub-harmonic lock */

typedef struct {
    double fs;                     /* update rate, Hz */
    double w[2 * STEADY_WFLC_M];   /* sin weights then cos weights */
    double bias;
    double w0;                     /* rad per update */
    double w0_min, w0_max;
    double phase_last;             /* phase used for the latest update */
    double phase_next;
    double mu, mu0, mub;
    double pow;                    /* running input power (deg^2) */
    /* front-end correction at the current frequency, per harmonic */
    double inv_mag[STEADY_WFLC_M];
    double phase_corr[STEADY_WFLC_M];
    uint64_t n;
} steady_wflc_t;

void steady_wflc_init(steady_wflc_t *f, double fs_hz, double f_init_hz);

/* One update with the high-passed tremor-band sample. Returns the error. */
double steady_wflc_update(steady_wflc_t *f, double s);

double steady_wflc_freq_hz(const steady_wflc_t *f);
double steady_wflc_amp_deg(const steady_wflc_t *f);   /* corrected amplitude */

/* Predicted TRUE tremor angle delta_s seconds after the latest update stamp. */
double steady_wflc_predict(const steady_wflc_t *f, double delta_s);

#endif
