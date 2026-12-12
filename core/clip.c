/*
 * clip.c - see clip.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "clip.h"
#include "filters.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char magic[4];
    uint32_t version, rate_hz, n, axes, flags, reserved[2];
    char label[32];
} clip_header_t;

_Static_assert(sizeof(clip_header_t) == 64, "clip header must be 64 bytes");

int steady_clip_load(const char *path, steady_clip_t *c)
{
    memset(c, 0, sizeof *c);
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    clip_header_t h;
    int ok = fread(&h, sizeof h, 1, f) == 1 && memcmp(h.magic, "STC1", 4) == 0 &&
             h.version == 1 && h.rate_hz == STEADY_RATE_HZ && h.axes == STEADY_AXES &&
             h.n >= 1000 && h.n <= 50u * 1000u * 1000u && (h.flags & STEADY_CLIP_HAS_TREMOR);
    if (ok) {
        size_t cnt = (size_t)h.n * h.axes;
        c->total = malloc(cnt * sizeof(float));
        ok = c->total && fread(c->total, sizeof(float), cnt, f) == cnt;
        if (ok && (h.flags & STEADY_CLIP_HAS_TREMOR)) {
            c->tremor = malloc(cnt * sizeof(float));
            ok = c->tremor && fread(c->tremor, sizeof(float), cnt, f) == cnt;
        }
        for (size_t i = 0; ok && i < cnt; i++)
            ok = isfinite(c->total[i]) && fabsf(c->total[i]) < 180.0f &&
                 (!c->tremor || isfinite(c->tremor[i]));
    }
    fclose(f);
    if (!ok) {
        steady_clip_free(c);
        return -1;
    }
    c->n = h.n;
    c->rate_hz = h.rate_hz;
    c->axes = h.axes;
    c->flags = h.flags;
    memcpy(c->label, h.label, 32);
    c->label[32] = '\0';
    return 0;
}

void steady_clip_free(steady_clip_t *c)
{
    free(c->total);
    free(c->tremor);
    memset(c, 0, sizeof *c);
}

int steady_clip_sine(steady_clip_t *c, uint32_t n, double f_hz, double amp_deg)
{
    memset(c, 0, sizeof *c);
    /* whole number of cycles so the clip loops cleanly */
    double cycles = floor(f_hz * n / STEADY_RATE_HZ + 0.5);
    double f = cycles * STEADY_RATE_HZ / n;
    c->total = malloc((size_t)n * STEADY_AXES * sizeof(float));
    c->tremor = malloc((size_t)n * STEADY_AXES * sizeof(float));
    if (!c->total || !c->tremor) {
        steady_clip_free(c);
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        double t = (double)i / STEADY_RATE_HZ;
        for (int a = 0; a < STEADY_AXES; a++) {
            double v = amp_deg * sin(2.0 * M_PI * f * t + a * 1.3) * (a ? 0.6 : 1.0);
            c->total[i * STEADY_AXES + a] = (float)v;
            c->tremor[i * STEADY_AXES + a] = (float)v;
        }
    }
    c->n = n;
    c->rate_hz = STEADY_RATE_HZ;
    c->axes = STEADY_AXES;
    c->flags = STEADY_CLIP_HAS_TREMOR;
    snprintf(c->label, sizeof c->label, "sine %.2f Hz %.1f deg", f, amp_deg);
    return 0;
}

/* ---- splitmix64 + Box-Muller ---- */
void steady_rng_seed(steady_rng_t *r, uint64_t seed)
{
    r->s = seed;
    r->have = 0;
}

static uint64_t splitmix64(uint64_t *s)
{
    uint64_t z = (*s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

double steady_rng_gauss(steady_rng_t *r)
{
    if (r->have) {
        r->have = 0;
        return r->spare;
    }
    double u1 = ((splitmix64(&r->s) >> 11) + 1.0) / 9007199254740993.0; /* (0,1] */
    double u2 = (splitmix64(&r->s) >> 11) / 9007199254740992.0;
    double m = sqrt(-2.0 * log(u1));
    r->spare = m * sin(2.0 * M_PI * u2);
    r->have = 1;
    return m * cos(2.0 * M_PI * u2);
}

void steady_imu_model_init(steady_imu_model_t *m, const steady_clip_t *clip,
                           uint64_t seed, float noise_dps)
{
    memset(m, 0, sizeof *m);
    m->clip = clip;
    steady_rng_seed(&m->rng, seed);
    m->noise_dps = noise_dps;
    if (noise_dps > 0.0f)
        for (int a = 0; a < STEADY_AXES; a++)
            m->bias_dps[a] = (float)(0.3 * steady_rng_gauss(&m->rng));
}

void steady_imu_model_sample(steady_imu_model_t *m, uint64_t k,
                             float gyro_dps[STEADY_AXES],
                             float hand_deg[STEADY_AXES], float tremor_deg[STEADY_AXES])
{
    const steady_clip_t *c = m->clip;
    int64_t kk = (int64_t)k;
    uint32_t i0 = steady_clip_idx(c, kk);
    uint32_t i1 = steady_clip_idx(c, kk - STEADY_SENSOR_DELAY_SAMPLES);
    uint32_t i2 = steady_clip_idx(c, kk - STEADY_SENSOR_DELAY_SAMPLES - 1);
    for (int a = 0; a < STEADY_AXES; a++) {
        float rate = (c->total[i1 * STEADY_AXES + a] - c->total[i2 * STEADY_AXES + a]) /
                     (float)STEADY_DT_S;
        float noise = m->noise_dps > 0.0f ? (float)(m->noise_dps * steady_rng_gauss(&m->rng)) : 0.0f;
        gyro_dps[a] = rate + m->bias_dps[a] + noise;
        hand_deg[a] = c->total[i0 * STEADY_AXES + a];
        tremor_deg[a] = c->tremor ? c->tremor[i0 * STEADY_AXES + a] : 0.0f;
    }
}
