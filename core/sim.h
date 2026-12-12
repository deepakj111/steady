/*
 * sim.h - the whole system in one process, for the host simulator, the
 * tests and the evaluation scripts. It wires the same pieces the QNX
 * processes run (IMU model, AI runtime, control law, world) in the order
 * the QNX schedule guarantees, with no real scheduling. It is a development
 * aid: timing claims come from QNX runs, never from here.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_SIM_H
#define STEADY_SIM_H

#include <stdint.h>
#include "clip.h"
#include "ctl.h"
#include "world.h"
#include "ai_model.h"

#define STEADY_SIM_HISTORY 1024u

typedef struct {
    const steady_clip_t *clip;
    steady_imu_model_t imu;
    steady_ctl_t ctl;
    steady_sim_world_t world;
    steady_ctl_settings_t set;
    steady_act_info_t act;
    int profile;
    uint64_t k;
    /* in-process AI, behaving like the steady-ai process */
    int ai_enabled;
    int ai_fault;
    int ai_latency_samples;            /* prediction visible this long after its stamp */
    uint64_t ai_dead_until;            /* AI "process" absent until this sample */
    int ai_was_dead;
    steady_frontend_t ai_fe;
    steady_ai_input_t ai_in;
    steady_ai_view_t ai_view;          /* what the loop sees */
    steady_ai_view_t ai_pending;
    uint64_t ai_pending_visible_k;
    int ai_has_pending;
    uint32_t ai_updates, ai_restarts;
    float gyro_hist[STEADY_SIM_HISTORY][STEADY_AXES];
    /* last cycle */
    steady_ctl_out_t out;
    int world_flags;
    float gyro[STEADY_AXES], hand[STEADY_AXES], tremor[STEADY_AXES];
    uint64_t src_count[6];
    uint64_t switches;
} steady_sim_t;

void steady_sim_init(steady_sim_t *s, const steady_clip_t *clip, int profile,
                     uint64_t seed, float gyro_noise_dps);
void steady_sim_set_profile(steady_sim_t *s, int profile);
void steady_sim_set_clip(steady_sim_t *s, const steady_clip_t *clip);
void steady_sim_step(steady_sim_t *s);
void steady_sim_kill_ai(steady_sim_t *s, uint32_t dead_samples);
double steady_sim_oracle(void *user, int axis, double k_target);

#endif
