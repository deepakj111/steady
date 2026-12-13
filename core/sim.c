/*
 * sim.c - see sim.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "sim.h"
#include <string.h>

static void ai_restart(steady_sim_t *s)
{
    steady_frontend_init(&s->ai_fe);
    steady_ai_input_reset(&s->ai_in);
    s->ai_has_pending = 0;
    /* like steady-ai on QNX: rebuild context from the sensor's 2 s ring */
    uint64_t start = s->k > STEADY_SIM_HISTORY ? s->k - STEADY_SIM_HISTORY + 1 : 0;
    for (uint64_t kk = start; kk < s->k; kk++)
        if (steady_frontend_push(&s->ai_fe, kk, s->gyro_hist[kk % STEADY_SIM_HISTORY]))
            steady_ai_input_push(&s->ai_in, s->ai_fe.dec);
}

void steady_sim_init(steady_sim_t *s, const steady_clip_t *clip, int profile,
                     uint64_t seed, float gyro_noise_dps)
{
    memset(s, 0, sizeof *s);
    s->clip = clip;
    steady_imu_model_init(&s->imu, clip, seed, gyro_noise_dps);
    steady_ctl_init(&s->ctl);
    steady_world_init(&s->world, profile);
    s->profile = profile;
    s->act.frame_samples = s->world.act.p->frame_samples;
    s->act.tau_ms = s->world.act.p->tau_ms;
    s->set.mode = STEADY_MODE_AUTO;
    s->set.oracle = steady_sim_oracle;
    s->set.oracle_user = s;
    s->ai_enabled = steady_ai_model_trained();
    s->ai_latency_samples = 1;
    steady_frontend_init(&s->ai_fe);
    steady_ai_input_reset(&s->ai_in);
}

void steady_sim_set_profile(steady_sim_t *s, int profile)
{
    steady_world_set_profile(&s->world, profile);
    s->profile = s->world.profile;
    s->act.frame_samples = s->world.act.p->frame_samples;
    s->act.tau_ms = s->world.act.p->tau_ms;
}

void steady_sim_set_clip(steady_sim_t *s, const steady_clip_t *clip)
{
    s->clip = clip;
    s->imu.clip = clip;
    steady_world_reset_counters(&s->world);
}

void steady_sim_kill_ai(steady_sim_t *s, uint32_t dead_samples)
{
    s->ai_dead_until = s->k + dead_samples;
    s->ai_was_dead = 1;
}

double steady_sim_oracle(void *user, int axis, double k_target)
{
    const steady_sim_t *s = user;
    const steady_clip_t *c = s->clip;
    if (!c->tremor)
        return 0.0;
    int64_t k0 = (int64_t)floor(k_target);
    double f = k_target - (double)k0;
    float a = c->tremor[steady_clip_idx(c, k0) * STEADY_AXES + axis];
    float b = c->tremor[steady_clip_idx(c, k0 + 1) * STEADY_AXES + axis];
    return a + f * (b - a);
}

static void ai_step(steady_sim_t *s)
{
    const uint64_t k = s->k;
    if (k < s->ai_dead_until)
        return;
    if (s->ai_was_dead) {           /* "guard restarted the process" */
        s->ai_was_dead = 0;
        s->ai_restarts++;
        ai_restart(s);
    }
    if (!steady_frontend_push(&s->ai_fe, k, s->gyro))
        return;
    steady_ai_input_push(&s->ai_in, s->ai_fe.dec);
    float pred[STEADY_AXES][STEADY_AI_NH];
    if (steady_ai_infer(&s->ai_in, pred) != 0)
        return;
    steady_ai_view_t v;
    if (s->ai_fault == STEADY_AI_FAULT_FROZEN && s->ai_view.present)
        v = s->ai_view;                       /* same values, fresh stamp */
    else {
        memset(&v, 0, sizeof v);
        memcpy(v.pred_deg, pred, sizeof pred);
    }
    v.present = 1;
    v.base_k = s->ai_fe.dec_k;
    v.n_h = STEADY_AI_NH;
    for (int i = 0; i < STEADY_AI_NH; i++)
        v.h_ms[i] = steady_ai_horizon_ms(i);
    v.updates = ++s->ai_updates;
    if (s->ai_fault == STEADY_AI_FAULT_WILD)
        for (int a = 0; a < STEADY_AXES; a++)
            for (int i = 0; i < STEADY_AI_NH; i++)
                v.pred_deg[a][i] = 45.0f * (((i + a) & 1) ? 1.0f : -1.0f);
    if (s->ai_fault == STEADY_AI_FAULT_NAN)
        v.pred_deg[0][3] = NAN;
    if (s->ai_fault == STEADY_AI_FAULT_INVERT)
        for (int a = 0; a < STEADY_AXES; a++)
            for (int i = 0; i < STEADY_AI_NH; i++)
                v.pred_deg[a][i] = -v.pred_deg[a][i];
    s->ai_pending = v;
    s->ai_has_pending = 1;
    s->ai_pending_visible_k = k + (uint64_t)s->ai_latency_samples +
                              (s->ai_fault == STEADY_AI_FAULT_LATE ? 15u : 0u);
}

void steady_sim_step(steady_sim_t *s)
{
    const uint64_t k = s->k;
    steady_imu_model_sample(&s->imu, k, s->gyro, s->hand, s->tremor);
    memcpy(s->gyro_hist[k % STEADY_SIM_HISTORY], s->gyro, sizeof s->gyro);

    if (s->ai_enabled) {
        if (s->ai_has_pending && k >= s->ai_pending_visible_k) {
            s->ai_view = s->ai_pending;
            s->ai_has_pending = 0;
        }
        ai_step(s);   /* runs "in parallel"; its output shows up next cycles */
    }

    steady_ctl_step(&s->ctl, k, s->gyro, s->ai_enabled ? &s->ai_view : NULL,
                    &s->act, &s->set, &s->out);
    if (s->out.changed)
        s->switches++;
    if (s->out.src < 6)
        s->src_count[s->out.src]++;
    steady_world_command(&s->world, k, s->out.cmd_deg);
    s->world_flags = steady_world_step(&s->world, k, s->hand, s->tremor);
    s->k++;
}
