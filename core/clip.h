/*
 * clip.h - tremor clip files (.stc) and the simulated IMU that plays them.
 *
 * File layout, little-endian:
 *   64-byte header: "STC1", u32 version(1), u32 rate_hz(500), u32 n,
 *                   u32 axes(2), u32 flags (bit0: tremor truth present),
 *                   u32 reserved[2], char label[32]
 *   float total[n][axes]    true handle angle, degrees (voluntary + tremor)
 *   float tremor[n][axes]   true tremor component, degrees (if flag bit0)
 * Clips are made loop-seamless by the host tools, so playback wraps.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_CLIP_H
#define STEADY_CLIP_H

#include <stdint.h>
#include "../common/steady_config.h"

#define STEADY_CLIP_HAS_TREMOR 1u

typedef struct {
    uint32_t n, rate_hz, axes, flags;
    char label[33];
    float *total;     /* n * axes */
    float *tremor;    /* n * axes, or NULL */
} steady_clip_t;

int steady_clip_load(const char *path, steady_clip_t *c);   /* 0 ok, -1 error */
void steady_clip_free(steady_clip_t *c);
/* Build an in-memory clip of a pure sine (for tests and the codelab). */
int steady_clip_sine(steady_clip_t *c, uint32_t n, double f_hz, double amp_deg);

static inline uint32_t steady_clip_idx(const steady_clip_t *c, int64_t k)
{
    int64_t m = k % (int64_t)c->n;
    return (uint32_t)(m < 0 ? m + c->n : m);
}

/* ---- deterministic noise ---- */
typedef struct { uint64_t s; int have; double spare; } steady_rng_t;
void steady_rng_seed(steady_rng_t *r, uint64_t seed);
double steady_rng_gauss(steady_rng_t *r);

/* ---- the simulated IMU ---- */
typedef struct {
    const steady_clip_t *clip;
    steady_rng_t rng;
    float noise_dps;
    float bias_dps[STEADY_AXES];
} steady_imu_model_t;

void steady_imu_model_init(steady_imu_model_t *m, const steady_clip_t *clip,
                           uint64_t seed, float noise_dps);
/* Gyro for sample k: derivative of the true angle, one sample late, plus
 * bias and white noise. Also returns the world truth for sample k. */
void steady_imu_model_sample(steady_imu_model_t *m, uint64_t k,
                             float gyro_dps[STEADY_AXES],
                             float hand_deg[STEADY_AXES], float tremor_deg[STEADY_AXES]);

#endif
