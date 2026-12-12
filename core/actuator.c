/*
 * actuator.c - see actuator.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "actuator.h"
#include "filters.h"
#include <string.h>

const steady_act_profile_t STEADY_ACT_PROFILES[STEADY_ACT_NPROFILES] = {
    { "hobby",   10, 10.0f, 500.0f, 0.15f, STEADY_SERVO_LIMIT_DEG },
    { "digital",  2,  4.0f, 900.0f, 0.05f, STEADY_SERVO_LIMIT_DEG },
};

void steady_actuator_set_profile(steady_actuator_t *a, int profile)
{
    if (profile < 0 || profile >= STEADY_ACT_NPROFILES)
        profile = STEADY_ACT_HOBBY;
    a->p = &STEADY_ACT_PROFILES[profile];
    a->kf = 1.0 - exp(-STEADY_DT_S * 1000.0 / a->p->tau_ms);
}

void steady_actuator_init(steady_actuator_t *a, int profile)
{
    memset(a, 0, sizeof *a);
    steady_actuator_set_profile(a, profile);
}

void steady_actuator_step(steady_actuator_t *a, uint64_t k, const float target[STEADY_AXES])
{
    const steady_act_profile_t *p = a->p;
    if ((k % (uint64_t)p->frame_samples) == 0) {
        for (int i = 0; i < STEADY_AXES; i++) {
            float t = isfinite(target[i]) ? target[i] : 0.0f;
            a->latched[i] = steady_clampf(t, -p->limit_deg, p->limit_deg);
        }
    }
    const float max_step = p->rate_dps * (float)STEADY_DT_S;
    for (int i = 0; i < STEADY_AXES; i++) {
        float err = a->latched[i] - a->pos[i];
        if (fabsf(err) < p->deadband_deg)
            continue;
        float step = (float)(a->kf * err);
        a->pos[i] += steady_clampf(step, -max_step, max_step);
    }
}
