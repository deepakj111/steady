/*
 * world.c - see world.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "world.h"
#include <string.h>

#define SCORE_BETA (STEADY_DT_S / 4.0)   /* ~4 s running window */

void steady_world_init(steady_sim_world_t *w, int profile)
{
    memset(w, 0, sizeof *w);
    steady_actuator_init(&w->act, profile);
    w->profile = profile;
    steady_soup_init(&w->plain);
    steady_soup_init(&w->steady);
    w->safe = 1;   /* centred until the first command arrives */
}

void steady_world_set_profile(steady_sim_world_t *w, int profile)
{
    steady_actuator_set_profile(&w->act, profile);
    w->profile = (int)(w->act.p - STEADY_ACT_PROFILES);
}

void steady_world_reset_counters(steady_sim_world_t *w)
{
    w->spills_plain_base = w->plain.spills;
    w->spills_steady_base = w->steady.spills;
    w->steps_since_reset = 0;
    w->p_trem = w->p_res = 0.0;
    w->sum_trem = w->sum_res = 0.0;
}

int steady_world_command(steady_sim_world_t *w, uint64_t cmd_k, const float cmd_deg[STEADY_AXES])
{
    for (int a = 0; a < STEADY_AXES; a++)
        if (!isfinite(cmd_deg[a]))
            return -1;
    if (w->have_cmd && cmd_k < w->cmd_k)
        return -1;   /* out of order: keep the newer one */
    if (w->have_cmd && cmd_k > w->cmd_k) {
        memcpy(w->prev_cmd, w->cmd, sizeof w->cmd);
        w->prev_k = w->cmd_k;
        w->have_prev = 1;
    }
    for (int a = 0; a < STEADY_AXES; a++)
        w->cmd[a] = steady_clampf(cmd_deg[a], -STEADY_SERVO_LIMIT_DEG, STEADY_SERVO_LIMIT_DEG);
    w->cmd_k = cmd_k;
    w->have_cmd = 1;
    w->cmds++;
    return 0;
}

int steady_world_step(steady_sim_world_t *w, uint64_t k,
                      const float hand_deg[STEADY_AXES], const float tremor_deg[STEADY_AXES])
{
    int flags = 0;
    w->k = k;

    /* The command for this step is the newest one computed from a sample no
     * later than k. On the target the loop's command for k+1 can reach
     * servo-sim before servo-sim has stepped k (the loop's message outranks
     * the step pulse): that one waits for the next step. */
    const float *cmd = w->cmd;
    uint64_t cmd_k = w->cmd_k;
    if (w->have_cmd && cmd_k > k && w->have_prev && w->prev_k <= k) {
        cmd = w->prev_cmd;
        cmd_k = w->prev_k;
    }

    /* watchdog: no fresh command for 50 ms => centre the spoon */
    int stale = !w->have_cmd || k > cmd_k + STEADY_WATCHDOG_SAMPLES;
    if (stale && !w->safe) {
        w->safe = 1;
        w->watchdog_trips++;
        flags |= STEADY_WORLD_SAFE_ENTER;
    } else if (!stale && w->safe) {
        w->safe = 0;
        flags |= STEADY_WORLD_SAFE_EXIT;
    }
    if (!w->safe && cmd_k < k) {
        w->late_cmds++;   /* the command for this step did not arrive in time */
        flags |= STEADY_WORLD_LATE;
    }

    static const float zero[STEADY_AXES] = { 0 };
    steady_actuator_step(&w->act, k, w->safe ? zero : cmd);

    double e_t = 0.0, e_r = 0.0;
    float res[STEADY_AXES];
    for (int a = 0; a < STEADY_AXES; a++) {
        w->hand[a] = hand_deg[a];
        w->bowl[a] = hand_deg[a] + w->act.pos[a];
        res[a] = tremor_deg[a] + w->act.pos[a];   /* tremor left at the bowl */
        e_t += (double)tremor_deg[a] * tremor_deg[a];
        e_r += (double)res[a] * res[a];
    }
    w->p_trem += SCORE_BETA * (e_t - w->p_trem);
    w->p_res += SCORE_BETA * (e_r - w->p_res);
    w->sum_trem += e_t;
    w->sum_res += e_r;

    /* intended orientation = hand - tremor, so the tilt away from it is: */
    if (steady_soup_step(&w->plain, tremor_deg))
        flags |= STEADY_WORLD_SPILL_PLAIN;
    if (steady_soup_step(&w->steady, res))
        flags |= STEADY_WORLD_SPILL_STEADY;
    w->steps_since_reset++;
    return flags;
}

float steady_world_reduction(const steady_sim_world_t *w)
{
    if (w->p_trem < 1e-6)
        return 0.0f;
    return (float)(1.0 - sqrt(w->p_res / w->p_trem));
}

float steady_world_reduction_total(const steady_sim_world_t *w)
{
    if (w->sum_trem < 1e-6)
        return 0.0f;
    return (float)(1.0 - sqrt(w->sum_res / w->sum_trem));
}

void steady_world_export(const steady_sim_world_t *w, steady_world_t *o)
{
    o->magic = STEADY_MAGIC_WORLD;
    o->version = STEADY_SHM_VERSION;
    o->k = w->k;
    for (int a = 0; a < STEADY_AXES; a++) {
        o->hand_deg[a] = w->hand[a];
        o->act_deg[a] = w->act.pos[a];
        o->bowl_deg[a] = w->bowl[a];
        o->plain_rel_deg[a] = w->plain.rel[a];
        o->steady_rel_deg[a] = w->steady.rel[a];
    }
    o->reduction = steady_world_reduction(w);
    o->reduction_total = steady_world_reduction_total(w);
    o->rms_tremor_deg = (float)sqrt(w->p_trem);
    o->rms_residual_deg = (float)sqrt(w->p_res);
    o->spills_plain = w->plain.spills - w->spills_plain_base;
    o->spills_steady = w->steady.spills - w->spills_steady_base;
    o->minutes = (float)(w->steps_since_reset * STEADY_DT_S / 60.0);
    o->profile = (uint32_t)w->profile;
    o->frame_samples = (uint32_t)w->act.p->frame_samples;
    o->tau_ms = w->act.p->tau_ms;
    o->safe_state = (uint32_t)w->safe;
    o->watchdog_trips = w->watchdog_trips;
    o->late_cmds = w->late_cmds;
    o->cmds = w->cmds;
    o->last_cmd_k = w->cmd_k;
}
