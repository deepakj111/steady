/*
 * actuator.h - model of a two-axis servo gimbal in the spoon handle.
 *
 * Three behaviours of real servos, each a source of delay the controller
 * must predict through:
 *   1. frame latch: a new target is taken only every frame (PWM period);
 *   2. first-order mechanical lag (tau) with a slew-rate limit;
 *   3. a dead band: errors smaller than it are ignored.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_ACTUATOR_H
#define STEADY_ACTUATOR_H

#include <stdint.h>
#include "../common/steady_config.h"

typedef struct {
    const char *name;
    int frame_samples;     /* latch period in 2 ms samples */
    float tau_ms;
    float rate_dps;
    float deadband_deg;
    float limit_deg;
} steady_act_profile_t;

#define STEADY_ACT_HOBBY   0   /* 20 ms frame: cheap analogue servo */
#define STEADY_ACT_DIGITAL 1   /* 4 ms frame: fast digital servo */
#define STEADY_ACT_NPROFILES 2

extern const steady_act_profile_t STEADY_ACT_PROFILES[STEADY_ACT_NPROFILES];

typedef struct {
    const steady_act_profile_t *p;
    float latched[STEADY_AXES];
    float pos[STEADY_AXES];
    double kf;              /* 1 - exp(-dt/tau) */
} steady_actuator_t;

void steady_actuator_init(steady_actuator_t *a, int profile);
void steady_actuator_set_profile(steady_actuator_t *a, int profile);
/* Advance one 2 ms sample. target is the newest command (or 0 in safe state). */
void steady_actuator_step(steady_actuator_t *a, uint64_t k, const float target[STEADY_AXES]);

#endif
