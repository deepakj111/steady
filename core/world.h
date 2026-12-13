/*
 * world.h - the simulated physical world: the hand, the actuator, the
 * two spoons (ordinary and Steady), the soup, the watchdog and the scores.
 * servo-sim on QNX and steady-hostsim on Linux both run this code.
 *
 * Timing convention: a command computed from sample k must arrive before
 * the world advances past step k. On QNX, servo-sim steps the world to k
 * when sample k+1 arrives, so "on time" means "within one period".
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_WORLD_H
#define STEADY_WORLD_H

#include <stdint.h>
#include "actuator.h"
#include "soup.h"
#include "../common/steady_shm.h"

enum {
    STEADY_WORLD_SPILL_PLAIN = 1,
    STEADY_WORLD_SPILL_STEADY = 2,
    STEADY_WORLD_SAFE_ENTER = 4,
    STEADY_WORLD_SAFE_EXIT = 8,
    STEADY_WORLD_LATE = 16
};

typedef struct {
    steady_actuator_t act;
    int profile;
    steady_soup_t plain, steady;
    float cmd[STEADY_AXES];
    uint64_t cmd_k;          /* sample the newest command was computed from */
    int have_cmd;
    float prev_cmd[STEADY_AXES];   /* the one before it: a command can arrive */
    uint64_t prev_k;               /* before the step it is not for has run   */
    int have_prev;
    uint64_t cmds;
    int safe;
    uint32_t watchdog_trips, late_cmds;
    double p_trem, p_res;    /* running mean squares, about 4 s (the live dashboard) */
    double sum_trem, sum_res; /* totals since the last counter reset (evaluation) */
    uint64_t k, steps_since_reset;
    uint32_t spills_plain_base, spills_steady_base;
    float hand[STEADY_AXES], bowl[STEADY_AXES];
} steady_sim_world_t;

void steady_world_init(steady_sim_world_t *w, int profile);
void steady_world_set_profile(steady_sim_world_t *w, int profile);
void steady_world_reset_counters(steady_sim_world_t *w);
/* A new command computed from sample cmd_k. Returns 0, or -1 if rejected. */
int steady_world_command(steady_sim_world_t *w, uint64_t cmd_k, const float cmd_deg[STEADY_AXES]);
/* Advance the world to step k. Returns STEADY_WORLD_* flags. */
int steady_world_step(steady_sim_world_t *w, uint64_t k,
                      const float hand_deg[STEADY_AXES], const float tremor_deg[STEADY_AXES]);
/* Copy state into the shared-memory record (caller handles the seqlock). */
void steady_world_export(const steady_sim_world_t *w, steady_world_t *out);
float steady_world_reduction(const steady_sim_world_t *w);         /* last ~4 s */
float steady_world_reduction_total(const steady_sim_world_t *w);   /* since the last reset */

#endif
