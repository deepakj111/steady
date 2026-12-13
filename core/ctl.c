/*
 * ctl.c - see ctl.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "ctl.h"
#include <string.h>

#define CTL_MAX_LAG_GAIN 1.3

void steady_ctl_init(steady_ctl_t *c)
{
    memset(c, 0, sizeof *c);
    steady_frontend_init(&c->fe);
    for (int a = 0; a < STEADY_AXES; a++)
        steady_wflc_init(&c->wflc[a], STEADY_DEC_RATE_HZ, 6.0);
    steady_trust_init(&c->trust);
    c->src = STEADY_SRC_NONE;
    c->reason = STEADY_WHY_WARMUP;
}

int steady_ai_view_check(const steady_ai_view_t *v, uint64_t k_now)
{
    if (!v || !v->present)
        return STEADY_WHY_AI_ABSENT;
    if (v->n_h != STEADY_AI_NH || v->base_k > k_now)
        return STEADY_WHY_AI_RANGE;
    if (k_now - v->base_k > STEADY_AI_MAX_AGE_SAMPLES)
        return STEADY_WHY_AI_STALE;
    for (int i = 0; i < STEADY_AI_NH; i++) {
        float expect = STEADY_AI_H0_MS + STEADY_AI_HSTEP_MS * (float)i;
        if (!isfinite(v->h_ms[i]) || fabsf(v->h_ms[i] - expect) > 0.01f)
            return STEADY_WHY_AI_RANGE;
    }
    for (int a = 0; a < STEADY_AXES; a++)
        for (int i = 0; i < STEADY_AI_NH; i++) {
            if (!isfinite(v->pred_deg[a][i]))
                return STEADY_WHY_AI_NAN;
            if (fabsf(v->pred_deg[a][i]) > STEADY_AI_MAX_PRED_DEG)
                return STEADY_WHY_AI_RANGE;
        }
    return STEADY_WHY_OK;
}

int steady_ai_view_at(const steady_ai_view_t *v, double off_ms, float out[STEADY_AXES])
{
    const int n = STEADY_AI_NH;
    if (!(off_ms >= 0.0) || off_ms > v->h_ms[n - 1] + 1e-3)
        return -1;
    int i;
    if (off_ms <= v->h_ms[0]) {
        i = 0;   /* below the first horizon: extrapolate from the first two */
    } else {
        i = (int)((off_ms - v->h_ms[0]) / STEADY_AI_HSTEP_MS);
        if (i > n - 2)
            i = n - 2;
    }
    double frac = (off_ms - v->h_ms[i]) / (v->h_ms[i + 1] - v->h_ms[i]);
    for (int a = 0; a < STEADY_AXES; a++)
        out[a] = (float)(v->pred_deg[a][i] + frac * (v->pred_deg[a][i + 1] - v->pred_deg[a][i]));
    return 0;
}

void steady_ctl_step(steady_ctl_t *c, uint64_t k, const float gyro_dps[STEADY_AXES],
                     const steady_ai_view_t *ai, const steady_act_info_t *act,
                     const steady_ctl_settings_t *set, steady_ctl_out_t *out)
{
    static const float zero[STEADY_AXES] = { 0 };
    memset(out, 0, sizeof *out);
    c->n++;

    /* 0. the sensor is input too: range-check it */
    int sensor_ok = 1;
    for (int a = 0; a < STEADY_AXES; a++)
        if (!isfinite(gyro_dps[a]) || fabsf(gyro_dps[a]) > STEADY_MAX_GYRO_DPS)
            sensor_ok = 0;
    int produced = steady_frontend_push(&c->fe, k, sensor_ok ? gyro_dps : zero);

    /* 1. is the AI's output usable at all this cycle? */
    int ai_why = steady_ai_view_check(ai, k);
    if (ai_why == STEADY_WHY_OK && ai->updates != c->last_ai_updates) {
        int same = memcmp(ai->pred_deg, c->last_ai, sizeof c->last_ai) == 0;
        c->frozen_count = same ? c->frozen_count + 1 : 0;
        memcpy(c->last_ai, ai->pred_deg, sizeof c->last_ai);
        c->last_ai_updates = ai->updates;
    }
    if (ai_why == STEADY_WHY_OK && c->frozen_count >= STEADY_AI_FROZEN_UPDATES)
        ai_why = STEADY_WHY_AI_FROZEN;

    /* 2. 125 Hz work: WFLC update, and the referee scores past forecasts */
    if (produced) {
        for (int a = 0; a < STEADY_AXES; a++)
            steady_wflc_update(&c->wflc[a], c->fe.dec_hp[a]);
        steady_trust_step(&c->trust, c->fe.dec_k, c->fe.dec);
    }

    /* 3. actuator-aware horizon */
    /* The actuator holds a latched target for F samples (centre (F-1)/2) and
     * follows it with a sampled first-order lag a = exp(-T/tau), whose
     * delay and gain at the tracked frequency are computed exactly. */
    int F = (act && act->frame_samples > 0) ? act->frame_samples : 1;
    double tau = act ? act->tau_ms * 1e-3 : 0.0;
    double f0 = 0.0;
    for (int a = 0; a < STEADY_AXES; a++)
        f0 += steady_wflc_freq_hz(&c->wflc[a]) / STEADY_AXES;
    double wT = 2.0 * M_PI * f0 * STEADY_DT_S;
    double lag_samples = 0.0, gain = 1.0;
    if (tau > 0.0 && wT > 0.0) {
        double al = exp(-STEADY_DT_S / tau);
        double re = 1.0 - al * cos(wT), im = al * sin(wT);
        lag_samples = atan2(im, re) / wT;
        gain = steady_clampd(hypot(re, im) / (1.0 - al), 1.0, CTL_MAX_LAG_GAIN);
    }
    uint64_t rem = k % (uint64_t)F;
    uint64_t k_latch = rem == 0 ? k : k + ((uint64_t)F - rem);
    double h_samples = (double)(k_latch - k) + (F - 1) / 2.0 + lag_samples;
    double k_target = (double)k + h_samples;
    out->horizon_ms = (float)(h_samples * STEADY_DT_S * 1000.0);

    /* 3b. both forecasts for this command's own target instant. When the
     * actuator will latch this command, they go to the referee: it scores
     * exactly what can move the spoon, at the horizon actually used. */
    double since_stamp = (k_target - (double)c->fe.dec_k) * STEADY_DT_S;
    float wp[STEADY_AXES], ap[STEADY_AXES];
    for (int a = 0; a < STEADY_AXES; a++)
        wp[a] = (float)steady_wflc_predict(&c->wflc[a], since_stamp);
    double ai_off_ms = 0.0;
    int have_ap = 0;
    if (ai_why == STEADY_WHY_OK) {
        ai_off_ms = (k_target - (double)ai->base_k) * (STEADY_DT_S * 1000.0);
        have_ap = steady_ai_view_at(ai, ai_off_ms, ap) == 0;
    }
    if (k_latch == k)
        steady_trust_offer(&c->trust, k_target, wp, have_ap ? ap : NULL);

    /* 3c. a second witness, in the same cycle. The referee can score a
     * forecast only once its target instant has passed and the band-pass has
     * caught up (about 0.1 s, plus its averaging), so an AI that turns
     * against the tremor would keep the servo for a third of a second. While
     * the WFLC has a good record, a right AI cannot be far from it: an AI
     * that disagrees with it by more than three times the WFLC's own power
     * (a turned one: four times) is ruled out at once, and stays out until
     * the referee has scored it. */
    if (have_ap) {
        double d = 0.0, p = 0.0;
        for (int a = 0; a < STEADY_AXES; a++) {
            double e = (double)ap[a] - wp[a];
            d += e * e;
            p += (double)wp[a] * wp[a];
        }
        c->dis += 0.1 * (d - c->dis);              /* about 20 ms */
        c->wflc_pow += 0.02 * (p - c->wflc_pow);   /* about 100 ms */
        if (steady_trust_wflc_good(&c->trust) && c->dis > STEADY_AI_DISAGREE * c->wflc_pow)
            c->dis_hold = STEADY_AI_DISAGREE_HOLD;
    }
    if (c->dis_hold > 0) {
        c->dis_hold--;
        if (ai_why == STEADY_WHY_OK)
            ai_why = STEADY_WHY_AI_DISAGREES;
    }

    /* 4. choose who predicts */
    int mode = set ? set->mode : STEADY_MODE_AUTO;
    int src, why = STEADY_WHY_OK;
    if (!sensor_ok) {
        src = STEADY_SRC_SAFE;
        why = STEADY_WHY_INTERNAL;
    } else if (mode == STEADY_MODE_NONE) {
        src = STEADY_SRC_NONE;
        why = STEADY_WHY_CANCEL_OFF;
    } else if (c->n < STEADY_CTL_WARMUP_SAMPLES) {
        src = STEADY_SRC_NONE;
        why = STEADY_WHY_WARMUP;
    } else if (mode == STEADY_MODE_ORACLE && set->oracle) {
        src = STEADY_SRC_ORACLE;
        why = STEADY_WHY_FORCED;
    } else if (mode == STEADY_MODE_NOPRED) {
        src = STEADY_SRC_NOPRED;
        why = STEADY_WHY_FORCED;
    } else if (mode == STEADY_MODE_WFLC) {
        src = STEADY_SRC_WFLC;
        why = STEADY_WHY_FORCED;
    } else if (ai_why != STEADY_WHY_OK) {
        c->trust.ai_selected = 0;
        src = STEADY_SRC_WFLC;
        why = ai_why;
    } else if (mode == STEADY_MODE_AI) {
        src = STEADY_SRC_AI;
        why = STEADY_WHY_FORCED;
    } else {
        src = steady_trust_prefers_ai(&c->trust, &why) ? STEADY_SRC_AI : STEADY_SRC_WFLC;
    }
    /* do no harm: in automatic mode, act only if acting beats doing nothing */
    if (mode == STEADY_MODE_AUTO && (src == STEADY_SRC_AI || src == STEADY_SRC_WFLC)) {
        double err = src == STEADY_SRC_AI ? c->trust.err_ai : c->trust.err_wflc;
        if (!steady_trust_gate(&c->trust, err)) {
            src = STEADY_SRC_NONE;
            why = STEADY_WHY_NO_TREMOR;
        }
    }

    /* 5. predict the true tremor at the target instant */
    float pred[STEADY_AXES] = { 0 };
    if (src == STEADY_SRC_AI) {
        double reach_ms = ai->h_ms[STEADY_AI_NH - 1];
        if (have_ap) {
            memcpy(pred, ap, sizeof pred);
        } else if (!(k_latch > k && ai_off_ms > reach_ms && steady_ai_view_at(ai, reach_ms, pred) == 0)) {
            /* Beyond the AI's reach. Early in a long actuator frame that is
             * normal and harmless: a newer command replaces this one before
             * the latch, so the AI's farthest forecast stands in. A command
             * that could be latched falls back to the WFLC, and the WFLC
             * must pass the do-no-harm gate on its own record. */
            src = STEADY_SRC_WFLC;
            why = STEADY_WHY_AI_STALE;
            if (mode == STEADY_MODE_AUTO && !steady_trust_gate(&c->trust, c->trust.err_wflc)) {
                src = STEADY_SRC_NONE;
                why = STEADY_WHY_NO_TREMOR;
            }
        }
    }
    for (int a = 0; a < STEADY_AXES; a++) {
        switch (src) {
        case STEADY_SRC_WFLC:
            pred[a] = wp[a];
            break;
        case STEADY_SRC_NOPRED:
            pred[a] = (float)steady_wflc_predict(&c->wflc[a], (double)(k - c->fe.dec_k) * STEADY_DT_S);
            break;
        case STEADY_SRC_ORACLE:
            pred[a] = (float)set->oracle(set->oracle_user, a, k_target);
            break;
        case STEADY_SRC_AI:
            break;   /* already filled */
        default:
            pred[a] = 0.0f;
        }
    }

    /* 6. command: cancel the prediction, inside the safety envelope */
    float cmd[STEADY_AXES];
    const float max_step = STEADY_CMD_RATE_DPS * (float)STEADY_DT_S;
    for (int a = 0; a < STEADY_AXES; a++) {
        cmd[a] = (float)(-gain * pred[a]);
        if (!isfinite(cmd[a])) {
            src = STEADY_SRC_SAFE;
            why = STEADY_WHY_INTERNAL;
        }
    }
    const float safe_step = STEADY_SAFE_RATE_DPS * (float)STEADY_DT_S;
    for (int a = 0; a < STEADY_AXES; a++) {
        if (src == STEADY_SRC_SAFE) {
            /* level the bowl gently: an abrupt centring move can fling the
             * soup the way the tremor would */
            float l = isfinite(c->last_cmd[a]) ? c->last_cmd[a] : 0.0f;
            cmd[a] = l - steady_clampf(l, -safe_step, safe_step);
        } else {
            /* not cancelling (gate closed, warming up, switched off): the
             * target is level, reached at the same gentle rate */
            const float step = src == STEADY_SRC_NONE ? safe_step : max_step;
            cmd[a] = steady_clampf(cmd[a], -STEADY_CMD_LIMIT_DEG, STEADY_CMD_LIMIT_DEG);
            cmd[a] = c->last_cmd[a] + steady_clampf(cmd[a] - c->last_cmd[a], -step, step);
        }
        c->last_cmd[a] = cmd[a];
        out->pred_deg[a] = pred[a];
    }

    /* 7. optional injected delay: the predictor is NOT told about it */
    int extra = set ? set->extra_delay_samples : 0;
    if (extra < 0)
        extra = 0;
    if (extra > STEADY_MAX_EXTRA_DELAY_SAMPLES)
        extra = STEADY_MAX_EXTRA_DELAY_SAMPLES;
    const int R = STEADY_MAX_EXTRA_DELAY_SAMPLES + 1;
    memcpy(c->delay_ring[c->delay_pos], cmd, sizeof cmd);
    int rd = (c->delay_pos - extra + R) % R;
    memcpy(out->cmd_deg, src == STEADY_SRC_SAFE ? cmd : c->delay_ring[rd], sizeof cmd);
    c->delay_pos = (c->delay_pos + 1) % R;

    out->changed = (uint8_t)(src != c->src);
    c->src = (uint8_t)src;
    c->reason = (uint8_t)why;
    out->src = (uint8_t)src;
    out->reason = (uint8_t)why;
    out->wflc_hz = (float)f0;
    out->err_ai = (float)c->trust.err_ai;
    out->err_wflc = (float)c->trust.err_wflc;
    out->ai_age_samples = (ai && ai->present && ai->base_k <= k) ? (uint32_t)(k - ai->base_k) : 0xFFFFFFFFu;
}

const char *steady_src_name(int src)
{
    static const char *n[] = { "NONE", "WFLC", "AI", "NOPRED", "ORACLE", "SAFE" };
    return (src >= 0 && src <= 5) ? n[src] : "?";
}

const char *steady_reason_name(int r)
{
    static const char *n[] = { "ok", "warm-up", "AI absent", "AI stale", "AI NaN",
                               "AI out of range", "AI frozen", "AI earning trust",
                               "AI worse than WFLC", "forced", "cancel off", "internal fault",
                               "no tremor to cancel", "AI disagrees with WFLC" };
    return (r >= 0 && r <= 13) ? n[r] : "?";
}
