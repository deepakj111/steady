/*
 * telemetry.c - see telemetry.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "telemetry.h"
#include "ctl.h"
#include <stdio.h>
#include <string.h>

void steady_hist_add(steady_hist_t *h, uint32_t ns)
{
    uint32_t b = ns / STEADY_HIST_BIN_NS;
    if (b >= STEADY_HIST_BINS)
        b = STEADY_HIST_BINS - 1;
    h->bins[b]++;
    h->n++;
    if (ns > h->max_ns)
        h->max_ns = ns;
}

uint32_t steady_hist_percentile_ns(const steady_hist_t *h, double p)
{
    if (h->n == 0)
        return 0;
    uint64_t want = (uint64_t)(p * (double)h->n);
    uint64_t acc = 0;
    for (int b = 0; b < STEADY_HIST_BINS; b++) {
        acc += h->bins[b];
        if (acc > want)
            return (b == STEADY_HIST_BINS - 1) ? h->max_ns : (uint32_t)(b + 1) * STEADY_HIST_BIN_NS;
    }
    return h->max_ns;
}

static float fin(float x) { return isfinite(x) ? x : 0.0f; }

/* JSON-safe copy of a short label: printable ASCII, no quotes or backslashes */
static void safe_label(char *dst, size_t n, const char *src)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < n; i++) {
        char ch = src[i];
        dst[j++] = (ch >= 32 && ch < 127 && ch != '"' && ch != '\\') ? ch : '_';
    }
    dst[j] = '\0';
}

#define APPEND(...)                                                   \
    do {                                                              \
        int r_ = snprintf(buf + len, len < n ? n - len : 0, __VA_ARGS__); \
        if (r_ < 0) return -1;                                        \
        len += (size_t)r_;                                            \
    } while (0)

int steady_telem_json(char *buf, size_t n, const steady_telem_t *t)
{
    size_t len = 0;
    const steady_world_t *w = &t->world;
    char clip[40];
    safe_label(clip, sizeof clip, w->clip_label);
    APPEND("{\"type\":\"telemetry\",\"origin\":\"%s\",\"t_ns\":%lld,\"k\":%llu,",
           t->origin, (long long)t->t_ns, (unsigned long long)t->k);
    APPEND("\"hand\":[%.3f,%.3f],\"bowl\":[%.3f,%.3f],\"act\":[%.3f,%.3f],",
           fin(w->hand_deg[0]), fin(w->hand_deg[1]), fin(w->bowl_deg[0]), fin(w->bowl_deg[1]),
           fin(w->act_deg[0]), fin(w->act_deg[1]));
    APPEND("\"plain_rel\":[%.3f,%.3f],\"steady_rel\":[%.3f,%.3f],",
           fin(w->plain_rel_deg[0]), fin(w->plain_rel_deg[1]),
           fin(w->steady_rel_deg[0]), fin(w->steady_rel_deg[1]));
    APPEND("\"reduction\":%.4f,\"rms_tremor\":%.3f,\"rms_residual\":%.3f,"
           "\"spills_plain\":%u,\"spills_steady\":%u,\"minutes\":%.4f,",
           fin(w->reduction), fin(w->rms_tremor_deg), fin(w->rms_residual_deg),
           w->spills_plain, w->spills_steady, fin(w->minutes));
    APPEND("\"profile\":%u,\"frame_ms\":%u,\"tau_ms\":%.1f,\"safe\":%u,\"watchdog_trips\":%u,"
           "\"late_cmds\":%u,\"clip\":\"%s\",",
           w->profile, w->frame_samples * 2u, fin(w->tau_ms), w->safe_state, w->watchdog_trips,
           w->late_cmds, clip);
    APPEND("\"src\":\"%s\",\"reason\":\"%s\",\"horizon_ms\":%.2f,\"wflc_hz\":%.2f,"
           "\"err_ai\":%.5f,\"err_wflc\":%.5f,\"pred\":[%.3f,%.3f],\"cmd\":[%.3f,%.3f],\"ai_age\":%d,",
           steady_src_name(t->src), steady_reason_name(t->reason), fin(t->horizon_ms),
           fin(t->wflc_hz), fin(t->err_ai), fin(t->err_wflc), fin(t->pred_deg[0]),
           fin(t->pred_deg[1]), fin(t->cmd_deg[0]), fin(t->cmd_deg[1]),
           t->ai_age_samples == 0xFFFFFFFFu ? -1 : (int)t->ai_age_samples);
    APPEND("\"cycles\":%llu,\"misses\":%llu,\"wake_p50_us\":%.1f,\"wake_p99_us\":%.1f,"
           "\"wake_max_us\":%.1f,\"compute_max_us\":%.1f,\"total_max_us\":%.1f,",
           (unsigned long long)t->cycles, (unsigned long long)t->misses,
           t->wake_p50_ns / 1000.0, t->wake_p99_ns / 1000.0, t->wake_max_ns / 1000.0,
           t->compute_max_ns / 1000.0, t->total_max_ns / 1000.0);
    APPEND("\"ai_alive\":%d,\"ai_updates\":%u,\"ai_infer_max_us\":%.1f,\"ai_model\":%u,\"ai_pid\":%u,",
           t->ai_alive, t->ai_updates, t->ai_infer_max_ns / 1000.0, t->ai_model_id, t->ai_pid);
    APPEND("\"mode\":%u,\"ai_fault\":%u,\"delay_ms\":%u,\"ctl_prio\":%u,\"clip_index\":%u",
           t->mode, t->ai_fault, t->extra_delay_ms, t->ctl_prio, t->clip);
    if (t->hist) {
        APPEND(",\"hist_bin_us\":%u,\"hist\":[", STEADY_HIST_BIN_NS / 1000u);
        for (int b = 0; b < STEADY_HIST_BINS; b++)
            APPEND("%s%llu", b ? "," : "", (unsigned long long)t->hist->bins[b]);
        APPEND("]");
    }
    APPEND("}\n");
    return len < n ? (int)len : -1;
}

int steady_event_json(char *buf, size_t n, const steady_event_t *e)
{
    static const char *roles[] = { "?", "steady-ctl", "steady-ai", "steady-guard",
                                   "servo-sim", "imu-sim", "steady-tap" };
    char text[56];
    safe_label(text, sizeof text, e->text);
    const char *role = e->source < 7 ? roles[e->source] : "?";
    size_t len = 0;
    APPEND("{\"type\":\"event\",\"t_ns\":%lld,\"k\":%llu,\"source\":\"%s\",\"code\":%u,"
           "\"value\":%d,\"value2\":%d,\"text\":\"%s\"}\n",
           (long long)e->t_ns, (unsigned long long)e->k, role, e->code, e->value, e->value2, text);
    return len < n ? (int)len : -1;
}
