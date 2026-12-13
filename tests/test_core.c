/*
 * test_core.c - unit and closed-loop tests of the portable core.
 * Runs on the host with gcc (CI) and can be cross-built with qcc to run
 * on the QNX target too.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../core/filters.h"
#include "../core/frontend.h"
#include "../core/wflc.h"
#include "../core/actuator.h"
#include "../core/soup.h"
#include "../core/ctl.h"
#include "../core/sim.h"
#include "../core/telemetry.h"
#include "../common/steady_sync.h"

static int g_fail, g_pass;
#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (cond) { g_pass++; }                                       \
        else { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__);  \
               printf(__VA_ARGS__); printf("\n"); }                   \
    } while (0)

static double cmag(steady_cplx_t c) { return sqrt(c.re * c.re + c.im * c.im); }

static void test_filters(void)
{
    steady_biquad_t hp;
    steady_biquad_highpass(&hp, 1.5, 125.0, M_SQRT1_2);
    CHECK(cmag(steady_biquad_response(&hp, 0.01, 125.0)) < 1e-3, "HP passes DC");
    CHECK(fabs(cmag(steady_biquad_response(&hp, 6.0, 125.0)) - 1.0) < 0.05, "HP gain at 6 Hz");
    steady_fir_t fir;
    CHECK(steady_fir_bandpass(&fir, 81, 2.0, 14.0, 125.0) == 0, "FIR design");
    /* measure FIR gain on sines */
    double g6 = 0, g02 = 0;
    for (int pass = 0; pass < 2; pass++) {
        double f = pass ? 0.2 : 6.0, mx = 0;
        steady_fir_reset(&fir);
        for (int i = 0; i < 2000; i++) {
            double y = steady_fir_step(&fir, sin(2 * M_PI * f * i / 125.0));
            if (i > 500 && fabs(y) > mx) mx = fabs(y);
        }
        if (pass) g02 = mx; else g6 = mx;
    }
    CHECK(fabs(g6 - 1.0) < 0.05, "FIR gain at 6 Hz = %.3f", g6);
    CHECK(g02 < 0.1, "FIR rejects 0.2 Hz: %.3f", g02);
}

/* The front end's measured phase/gain must match its analytic response:
 * that is what lets the WFLC undo the filter's phase. */
static void test_frontend_response(void)
{
    const double f = 5.0, amp = 3.0;
    steady_clip_t clip;
    steady_clip_sine(&clip, 20000, f, amp);
    double fr = 0; /* actual frequency after rounding to whole cycles */
    sscanf(clip.label, "sine %lf", &fr);
    steady_imu_model_t imu;
    steady_imu_model_init(&imu, &clip, 1, 0.0f);
    steady_frontend_t fe;
    steady_frontend_init(&fe);
    double si = 0, co = 0;
    int n = 0;
    for (uint64_t k = 0; k < 15000; k++) {
        float g[2], h[2], t[2];
        steady_imu_model_sample(&imu, k, g, h, t);
        if (steady_frontend_push(&fe, k, g) && k > 5000) {
            /* project onto truth's phasor at the stamp time */
            double ph = 2 * M_PI * fr * (double)k / STEADY_RATE_HZ;
            si += fe.dec_hp[0] * sin(ph);
            co += fe.dec_hp[0] * cos(ph);
            n++;
        }
    }
    double meas_amp = 2.0 * hypot(si, co) / n / amp;
    double meas_ph = atan2(co, si);
    steady_cplx_t G = steady_frontend_response(fr);
    double pred_ph = atan2(G.im, G.re);
    double dph = fmod(meas_ph - pred_ph + 3 * M_PI, 2 * M_PI) - M_PI;
    CHECK(fabs(meas_amp - cmag(G)) < 0.02, "front-end gain %.3f vs %.3f", meas_amp, cmag(G));
    CHECK(fabs(dph) < 0.03, "front-end phase error %.4f rad", dph);
    steady_clip_free(&clip);
}

static void test_wflc_tracks_and_predicts(void)
{
    const double f = 6.0, amp = 2.0;
    steady_clip_t clip;
    steady_clip_sine(&clip, 30000, f, amp);
    steady_imu_model_t imu;
    steady_imu_model_init(&imu, &clip, 7, 0.5f);
    steady_frontend_t fe;
    steady_frontend_init(&fe);
    steady_wflc_t w;
    steady_wflc_init(&w, STEADY_DEC_RATE_HZ, 4.5);
    double se = 0, st = 0;
    for (uint64_t k = 0; k < 4000; k++) {
        float g[2], h[2], t[2];
        steady_imu_model_sample(&imu, k, g, h, t);
        if (!steady_frontend_push(&fe, k, g))
            continue;
        steady_wflc_update(&w, fe.dec_hp[0]);
        if (k > 2000) {
            double p = steady_wflc_predict(&w, 0.030);
            double truth = clip.tremor[steady_clip_idx(&clip, (int64_t)k + 15) * 2];
            se += (p - truth) * (p - truth);
            st += truth * truth;
        }
    }
    CHECK(fabs(steady_wflc_freq_hz(&w) - f) < 0.2, "WFLC freq %.2f", steady_wflc_freq_hz(&w));
    double rel = sqrt(se / st);
    CHECK(rel < 0.15, "WFLC 30 ms prediction error %.3f of amplitude", rel);
    printf("  wflc: f=%.2f Hz, 30 ms-ahead error %.1f%%\n", steady_wflc_freq_hz(&w), 100 * rel);
    steady_clip_free(&clip);
}

static void test_actuator(void)
{
    steady_actuator_t a;
    steady_actuator_init(&a, STEADY_ACT_HOBBY);
    float tgt[2] = { 10.0f, -10.0f };
    steady_actuator_step(&a, 1, tgt);       /* not a frame boundary */
    CHECK(a.latched[0] == 0.0f, "hobby servo ignores commands between frames");
    steady_actuator_step(&a, 10, tgt);
    CHECK(a.latched[0] == 10.0f, "latched at frame");
    for (uint64_t k = 11; k < 200; k++)
        steady_actuator_step(&a, k, tgt);
    CHECK(fabsf(a.pos[0] - 10.0f) < 0.2f && fabsf(a.pos[1] + 10.0f) < 0.2f, "settles");
    float big[2] = { 99.0f, NAN };
    steady_actuator_step(&a, 200, big);
    CHECK(a.latched[0] == STEADY_SERVO_LIMIT_DEG && a.latched[1] == 0.0f, "clamps and rejects NaN");
}

static uint32_t soup_spills(double amp, double f)
{
    steady_soup_t s;
    steady_soup_init(&s);
    for (int k = 0; k < 30000; k++) {   /* 60 s of tilt away from intent */
        float rel[2] = { (float)(amp * sin(2 * M_PI * f * k / 500.0)),
                         (float)(0.5 * amp * cos(2 * M_PI * f * k / 500.0)) };
        steady_soup_step(&s, rel);
    }
    return s.spills;
}

static void test_soup(void)
{
    CHECK(soup_spills(0.0, 5.0) == 0, "no tremor never spills");
    CHECK(soup_spills(5.0, 5.0) == 0, "tremor inside the free-board does not spill");
    uint32_t n = soup_spills(8.0, 5.0);
    CHECK(n > 300, "strong tremor spills (%u in 60 s)", n);
    steady_soup_t s;
    steady_soup_init(&s);
    float bad[2] = { NAN, 0.0f };
    for (int i = 0; i < 20; i++)
        steady_soup_step(&s, bad);
    CHECK(s.spills == 1, "NaN tilt counts as a spill, never as safe");
    /* a bowl swinging fast past the rim: the dips back inside (about 17 ms
     * per half-cycle at 9 Hz) are too short to re-arm, but it keeps pouring */
    uint32_t swing = 0;
    steady_soup_init(&s);
    for (int k = 0; k < 30000; k++) {
        float rel[2] = { (float)(12.0 * sin(2 * M_PI * 9.0 * k / 500.0)), 0.0f };
        steady_soup_step(&s, rel);
    }
    swing = s.spills;
    CHECK(swing > 200, "a sustained fast swing past the rim keeps counting (%u in 60 s)", swing);
}

static void test_ai_view_checks(void)
{
    steady_ai_view_t v;
    memset(&v, 0, sizeof v);
    CHECK(steady_ai_view_check(&v, 100) == STEADY_WHY_AI_ABSENT, "absent");
    v.present = 1;
    v.n_h = STEADY_AI_NH;
    v.base_k = 96;
    for (int i = 0; i < STEADY_AI_NH; i++) {
        v.h_ms[i] = 5.0f + 5.0f * i;
        v.pred_deg[0][i] = (float)i;
        v.pred_deg[1][i] = -(float)i;
    }
    CHECK(steady_ai_view_check(&v, 100) == STEADY_WHY_OK, "valid");
    float out[2];
    CHECK(steady_ai_view_at(&v, 12.5, out) == 0 && fabsf(out[0] - 1.5f) < 1e-5f, "interpolates");
    CHECK(steady_ai_view_at(&v, 2.5, out) == 0 && fabsf(out[0] + 0.5f) < 1e-5f, "extrapolates below 5 ms");
    CHECK(steady_ai_view_at(&v, 41.0, out) != 0, "refuses beyond 40 ms");
    CHECK(steady_ai_view_check(&v, 96 + STEADY_AI_MAX_AGE_SAMPLES + 1) == STEADY_WHY_AI_STALE, "stale");
    v.pred_deg[1][2] = NAN;
    CHECK(steady_ai_view_check(&v, 100) == STEADY_WHY_AI_NAN, "NaN");
    v.pred_deg[1][2] = 90.0f;
    CHECK(steady_ai_view_check(&v, 100) == STEADY_WHY_AI_RANGE, "wild");
    v.pred_deg[1][2] = 0.0f;
    v.h_ms[3] = 99.0f;
    CHECK(steady_ai_view_check(&v, 100) == STEADY_WHY_AI_RANGE, "bad horizon table");
}

typedef struct { double reduction; uint32_t spills_plain, spills_steady; uint64_t src[6]; } run_t;

static run_t run_loop(const steady_clip_t *clip, int profile, int mode, int extra, int seconds,
                      int ai_enabled)
{
    static steady_sim_t s;  /* large: keep off the stack */
    steady_sim_init(&s, clip, profile, 11, 0.5f);
    s.set.mode = mode;
    s.set.extra_delay_samples = extra;
    s.ai_enabled = ai_enabled;
    for (int i = 0; i < seconds * STEADY_RATE_HZ; i++) {
        if (i == 3 * STEADY_RATE_HZ)
            steady_world_reset_counters(&s.world);   /* score after warm-up */
        steady_sim_step(&s);
    }
    run_t r;
    r.reduction = steady_world_reduction(&s.world);
    steady_world_t w;
    steady_world_export(&s.world, &w);
    r.spills_plain = w.spills_plain;
    r.spills_steady = w.spills_steady;
    memcpy(r.src, s.src_count, sizeof r.src);
    return r;
}

static void test_closed_loop(void)
{
    steady_clip_t clip;
    steady_clip_sine(&clip, 20000, 5.0, 8.0);
    for (int p = 0; p < STEADY_ACT_NPROFILES; p++) {
        run_t none = run_loop(&clip, p, STEADY_MODE_NONE, 0, 12, 0);
        run_t nopred = run_loop(&clip, p, STEADY_MODE_NOPRED, 0, 12, 0);
        run_t wflc = run_loop(&clip, p, STEADY_MODE_WFLC, 0, 12, 0);
        printf("  %-7s: none %.2f  no-look-ahead %.2f  WFLC %.2f  spills plain %u steady %u\n",
               STEADY_ACT_PROFILES[p].name, none.reduction, nopred.reduction, wflc.reduction,
               wflc.spills_plain, wflc.spills_steady);
        CHECK(fabs(none.reduction) < 0.02, "no cancelling => no reduction");
        CHECK(wflc.reduction > 0.75, "%s WFLC reduction %.2f", STEADY_ACT_PROFILES[p].name, wflc.reduction);
        CHECK(wflc.reduction > nopred.reduction + 0.05, "look-ahead beats no look-ahead");
        CHECK(wflc.spills_steady < wflc.spills_plain, "fewer spills");
    }
    steady_clip_free(&clip);
}

/* With a perfect predictor, the only error left is the delay we inject;
 * residual must follow 2*sin(pi*f*tau). This validates the timing story. */
static void test_delay_formula(void)
{
    steady_clip_t clip;
    steady_clip_sine(&clip, 20000, 5.0, 4.0);
    double fr = 0;
    sscanf(clip.label, "sine %lf", &fr);
    run_t base = run_loop(&clip, STEADY_ACT_DIGITAL, STEADY_MODE_ORACLE, 0, 10, 0);
    printf("  oracle, no injected delay: residual %.3f\n", 1.0 - base.reduction);
    CHECK(base.reduction > 0.95, "oracle baseline %.3f", base.reduction);
    /* whole frames (F = 2 samples), so the latch grid does not alias the delay */
    for (int d = 4; d <= 20; d += 4) {   /* 8, 16, 24, 32, 40 ms */
        run_t r = run_loop(&clip, STEADY_ACT_DIGITAL, STEADY_MODE_ORACLE, d, 10, 0);
        double tau = d * STEADY_DT_S;
        double expect = 2.0 * sin(M_PI * fr * tau);
        double got = 1.0 - r.reduction;
        printf("  delay %2d ms: residual %.3f, formula %.3f\n", d * 2, got, expect);
        CHECK(fabs(got - expect) < 0.01, "residual vs formula at %d ms", d * 2);
    }
    steady_clip_free(&clip);
}

/* The AI must lose control on every kind of bad output, and win it back
 * only by measured accuracy. Uses a perfect "AI" fed from the oracle. */
/* A tremor whose amplitude and frequency wander, as real tremor does. */
static void make_wandering_clip(steady_clip_t *c, uint32_t n)
{
    steady_clip_sine(c, n, 5.0, 1.0);
    double ph = 0.0;
    for (uint32_t i = 0; i < n; i++) {
        double t = (double)i / STEADY_RATE_HZ;
        double f = 5.5 + 1.5 * sin(2 * M_PI * t / (n / 500.0) * 3.0);
        double amp = 3.0 * (1.0 + 0.6 * sin(2 * M_PI * t / (n / 500.0) * 7.0));
        ph += 2 * M_PI * f / STEADY_RATE_HZ;
        for (int a = 0; a < 2; a++) {
            float v = (float)(amp * sin(ph + a) * (a ? 0.6 : 1.0));
            c->total[i * 2 + a] = c->tremor[i * 2 + a] = v;
        }
    }
}

static void test_trust(void)
{
    steady_clip_t clip;
    make_wandering_clip(&clip, 20000);
    static steady_sim_t s;
    steady_sim_init(&s, &clip, STEADY_ACT_HOBBY, 3, 0.5f);
    s.ai_enabled = 0;   /* we drive the view by hand */
    steady_ai_view_t v;
    memset(&v, 0, sizeof v);
    v.n_h = STEADY_AI_NH;
    for (int i = 0; i < STEADY_AI_NH; i++)
        v.h_ms[i] = 5.0f + 5.0f * i;
    int ai_led = 0, phase_ok = 1;
    for (int i = 0; i < 6000; i++) {
        uint64_t k = s.k;
        if (k % 4 == 3) {   /* a fresh, perfect prediction every 8 ms */
            v.present = 1;
            v.base_k = k;
            v.updates++;
            for (int a = 0; a < 2; a++)
                for (int h = 0; h < STEADY_AI_NH; h++)
                    v.pred_deg[a][h] = (float)steady_sim_oracle(&s, a, k + v.h_ms[h] / 2.0);
        }
        steady_imu_model_sample(&s.imu, k, s.gyro, s.hand, s.tremor);
        steady_ctl_step(&s.ctl, k, s.gyro, &v, &s.act, &s.set, &s.out);
        steady_world_command(&s.world, k, s.out.cmd_deg);
        steady_world_step(&s.world, k, s.hand, s.tremor);
        s.k++;
        if (i > 3000 && s.out.src == STEADY_SRC_AI)
            ai_led++;
        if (i > 1000 && s.out.src != STEADY_SRC_AI && s.out.src != STEADY_SRC_WFLC)
            phase_ok = 0;
    }
    printf("  trust: AI err %.4f, WFLC err %.4f deg^2, AI led %d/3000\n",
           s.ctl.trust.err_ai, s.ctl.trust.err_wflc, ai_led);
    CHECK(ai_led > 2900, "accurate AI earns control (%d/3000)", ai_led);
    CHECK(phase_ok, "always AI or WFLC after warm-up");

    /* bad outputs: each must hand control to WFLC on the very next cycle */
    const char *names[] = { "NaN", "wild", "stale" };
    for (int t = 0; t < 3; t++) {
        steady_ai_view_t bad = v;
        bad.updates++;
        if (t == 0) bad.pred_deg[0][2] = NAN;
        if (t == 1) bad.pred_deg[1][4] = 60.0f;
        if (t == 2) bad.base_k = s.k - STEADY_AI_MAX_AGE_SAMPLES - 1;
        steady_imu_model_sample(&s.imu, s.k, s.gyro, s.hand, s.tremor);
        steady_ctl_step(&s.ctl, s.k, s.gyro, &bad, &s.act, &s.set, &s.out);
        s.k++;
        CHECK(s.out.src == STEADY_SRC_WFLC, "%s AI output -> WFLC next cycle", names[t]);
        CHECK(fabsf(s.out.cmd_deg[0]) <= STEADY_CMD_LIMIT_DEG, "command clamped");
    }
    /* frozen: same numbers, fresh stamps */
    int frozen_seen = 0;
    for (int i = 0; i < 200; i++) {
        uint64_t k = s.k;
        if (k % 4 == 3) { v.base_k = k; v.updates++; }
        steady_imu_model_sample(&s.imu, k, s.gyro, s.hand, s.tremor);
        steady_ctl_step(&s.ctl, k, s.gyro, &v, &s.act, &s.set, &s.out);
        s.k++;
        if (s.out.reason == STEADY_WHY_AI_FROZEN)
            frozen_seen = 1;
    }
    CHECK(frozen_seen && s.out.src == STEADY_SRC_WFLC, "frozen AI detected");
    steady_clip_free(&clip);
}

/* An AI that is accurate at the referee's old 27 ms horizon but wrong at
 * the horizons the servo actually uses must not keep control: the referee
 * scores the forecast that is commanded, at its own target instant. */
static void horizon_attack(int profile, float lie_upto_ms, int *ai_led, double *reduction)
{
    steady_clip_t clip;
    make_wandering_clip(&clip, 20000);
    static steady_sim_t s;
    steady_sim_init(&s, &clip, profile, 3, 0.5f);
    s.ai_enabled = 0;
    steady_ai_view_t v;
    memset(&v, 0, sizeof v);
    v.n_h = STEADY_AI_NH;
    for (int i = 0; i < STEADY_AI_NH; i++)
        v.h_ms[i] = 5.0f + 5.0f * i;
    *ai_led = 0;
    for (int i = 0; i < 8000; i++) {
        uint64_t k = s.k;
        if (k % 4 == 3) {
            v.present = 1;
            v.base_k = k;
            v.updates++;
            for (int a = 0; a < 2; a++)
                for (int h = 0; h < STEADY_AI_NH; h++) {
                    float truth = (float)steady_sim_oracle(&s, a, k + v.h_ms[h] / 2.0);
                    v.pred_deg[a][h] = v.h_ms[h] <= lie_upto_ms ? -truth : truth;   /* inverted where it acts */
                }
        }
        if (i == 4000)
            steady_world_reset_counters(&s.world);
        steady_imu_model_sample(&s.imu, k, s.gyro, s.hand, s.tremor);
        steady_ctl_step(&s.ctl, k, s.gyro, &v, &s.act, &s.set, &s.out);
        steady_world_command(&s.world, k, s.out.cmd_deg);
        steady_world_step(&s.world, k, s.hand, s.tremor);
        s.k++;
        if (i >= 4000 && s.out.src == STEADY_SRC_AI)
            (*ai_led)++;
    }
    *reduction = steady_world_reduction(&s.world);
    steady_clip_free(&clip);
}

/* An AI that is perfect, earns the lead, then turns against the tremor at
 * every horizon: how long does it keep the servo, and how much worse than
 * no cancelling does it make the bowl in the 0.4 s after it turns? */
static void turncoat(int profile, int *led_ms, double *worst_ratio)
{
    steady_clip_t clip;
    make_wandering_clip(&clip, 20000);
    static steady_sim_t s;
    steady_sim_init(&s, &clip, profile, 3, 0.5f);
    s.ai_enabled = 0;
    steady_ai_view_t v;
    memset(&v, 0, sizeof v);
    v.n_h = STEADY_AI_NH;
    for (int i = 0; i < STEADY_AI_NH; i++)
        v.h_ms[i] = 5.0f + 5.0f * i;
    const int TURN = 6000;
    int last_ai = -1;
    double e_t = 0.0, e_r = 0.0;
    for (int i = 0; i < TURN + 1000; i++) {
        uint64_t k = s.k;
        if (k % 4 == 3) {
            v.present = 1;
            v.base_k = k;
            v.updates++;
            for (int a = 0; a < 2; a++)
                for (int h = 0; h < STEADY_AI_NH; h++) {
                    float truth = (float)steady_sim_oracle(&s, a, k + v.h_ms[h] / 2.0);
                    v.pred_deg[a][h] = i < TURN ? truth : -truth;
                }
        }
        steady_imu_model_sample(&s.imu, k, s.gyro, s.hand, s.tremor);
        steady_ctl_step(&s.ctl, k, s.gyro, &v, &s.act, &s.set, &s.out);
        steady_world_command(&s.world, k, s.out.cmd_deg);
        steady_world_step(&s.world, k, s.hand, s.tremor);
        s.k++;
        if (i >= TURN && s.out.src == STEADY_SRC_AI)
            last_ai = i - TURN;
        if (i >= TURN && i < TURN + 200)
            for (int a = 0; a < 2; a++) {
                float r = s.tremor[a] + s.world.act.pos[a];
                e_t += (double)s.tremor[a] * s.tremor[a];
                e_r += (double)r * r;
            }
    }
    *led_ms = 2 * (last_ai + 1);
    *worst_ratio = e_t > 0 ? sqrt(e_r / e_t) : 0.0;
    steady_clip_free(&clip);
}

static void test_turncoat(void)
{
    for (int p = 0; p < 2; p++) {
        int ms;
        double ratio;
        turncoat(p, &ms, &ratio);
        printf("  AI turns against the tremor (%s servo): it kept the servo %d ms; bowl motion in the next 0.4 s %.2fx an ordinary spoon's\n",
               p ? "digital" : "hobby", ms, ratio);
        CHECK(ms <= 60, "a turned AI loses the servo within 60 ms (%s: %d ms)", p ? "digital" : "hobby", ms);
    }
}

static void test_horizon_attack(void)
{
    int led;
    double red;
    horizon_attack(STEADY_ACT_DIGITAL, 20.0f, &led, &red);
    printf("  AI wrong only at 5-20 ms (digital servo): AI led %d/4000, tremor removed %.0f%%\n", led, 100 * red);
    CHECK(led < 200, "short-horizon liar loses control (digital: %d/4000)", led);
    CHECK(red > 0.0, "and does not make the tremor worse (digital: %.2f)", red);
    horizon_attack(STEADY_ACT_HOBBY, 30.0f, &led, &red);
    printf("  AI wrong only at 5-30 ms (hobby servo): AI led %d/4000, tremor removed %.0f%%\n", led, 100 * red);
    CHECK(led < 200, "short-horizon liar loses control (hobby: %d/4000)", led);
    CHECK(red > 0.0, "and does not make the tremor worse (hobby: %.2f)", red);
}

/* A sensor fault must level the bowl gently, not snap it to centre. */
static void test_safe_ramp(void)
{
    static steady_ctl_t c;
    steady_ctl_init(&c);
    c.last_cmd[0] = 10.0f;
    c.last_cmd[1] = -10.0f;
    c.n = STEADY_CTL_WARMUP_SAMPLES + 1;
    steady_act_info_t act = { 2, 4.0f };
    steady_ctl_settings_t set;
    memset(&set, 0, sizeof set);
    steady_ctl_out_t out;
    float bad[2] = { NAN, 0.0f };
    float prev = 10.0f;
    int ok = 1;
    for (int k = 0; k < 200; k++) {
        steady_ctl_step(&c, (uint64_t)k, bad, NULL, &act, &set, &out);
        float step = prev - out.cmd_deg[0];
        if (out.src != STEADY_SRC_SAFE || step < 0.0f || step > STEADY_SAFE_RATE_DPS * STEADY_DT_S + 1e-4f)
            ok = 0;
        prev = out.cmd_deg[0];
    }
    CHECK(ok, "sensor fault: safe state, ramping at no more than %.0f deg/s", (double)STEADY_SAFE_RATE_DPS);
    CHECK(fabsf(out.cmd_deg[0]) < 1e-4f && fabsf(out.cmd_deg[1]) < 1e-4f, "bowl level after the ramp");

    /* the same when cancelling stops for any other reason (here: switched off) */
    steady_ctl_init(&c);
    c.last_cmd[0] = 10.0f;
    c.n = STEADY_CTL_WARMUP_SAMPLES + 1;
    set.mode = STEADY_MODE_NONE;
    float calm[2] = { 0.0f, 0.0f };
    prev = 10.0f;
    ok = 1;
    for (int k = 0; k < 200; k++) {
        steady_ctl_step(&c, (uint64_t)k, calm, NULL, &act, &set, &out);
        float step = prev - out.cmd_deg[0];
        if (out.src != STEADY_SRC_NONE || step < 0.0f || step > STEADY_SAFE_RATE_DPS * STEADY_DT_S + 1e-4f)
            ok = 0;
        prev = out.cmd_deg[0];
    }
    CHECK(ok, "cancelling off: same %.0f deg/s ramp to level", (double)STEADY_SAFE_RATE_DPS);
    CHECK(fabsf(out.cmd_deg[0]) < 1e-4f, "bowl level after the ramp");
}

static void test_watchdog(void)
{
    steady_sim_world_t w;
    steady_world_init(&w, STEADY_ACT_DIGITAL);
    float hand[2] = { 0 }, trem[2] = { 0 }, cmd[2] = { 5.0f, 5.0f };
    int entered = 0, exited = 0;
    for (uint64_t k = 0; k < 400; k++) {
        if (k < 100)
            steady_world_command(&w, k, cmd);
        int fl = steady_world_step(&w, k, hand, trem);
        if (fl & STEADY_WORLD_SAFE_EXIT) exited = 1;
        if ((fl & STEADY_WORLD_SAFE_ENTER) && k > 100) {
            entered = 1;
            CHECK(k - 99 <= STEADY_WATCHDOG_SAMPLES + 1, "safe within 50 ms (%llu samples)",
                  (unsigned long long)(k - 99));
        }
    }
    CHECK(exited && entered, "watchdog engages when commands stop");
    CHECK(fabsf(w.act.pos[0]) < 0.1f, "spoon centred");
}

/* On the target the loop's command for k+1 can reach servo-sim before it has
 * stepped k: step k must still use the command computed for k. */
static void test_command_order(void)
{
    steady_sim_world_t w;
    steady_world_init(&w, STEADY_ACT_DIGITAL);   /* latches on even samples */
    float hand[2] = { 0 }, trem[2] = { 0 }, a[2] = { 3.0f, 3.0f }, b[2] = { 7.0f, 7.0f };
    steady_world_command(&w, 10, a);
    steady_world_command(&w, 11, b);   /* early: meant for step 11 */
    int fl = steady_world_step(&w, 10, hand, trem);
    CHECK(fabsf(w.act.latched[0] - 3.0f) < 1e-6f && !(fl & STEADY_WORLD_LATE),
          "an early command waits for its own step (latched %.1f)", (double)w.act.latched[0]);
    steady_world_step(&w, 11, hand, trem);
    steady_world_command(&w, 12, b);
    steady_world_step(&w, 12, hand, trem);
    CHECK(fabsf(w.act.latched[0] - 7.0f) < 1e-6f, "and is used at its step (latched %.1f)", (double)w.act.latched[0]);
}

static void test_shm_helpers_and_json(void)
{
    static steady_pred_slot_t slot;
    steady_seq_write_begin(&slot.seq);
    slot.updates = 7;
    steady_pred_slot_t copy;
    CHECK(steady_seq_read(&slot, &copy, sizeof copy, &slot.seq) == 0, "reader refuses half-written record");
    steady_seq_write_end(&slot.seq);
    CHECK(steady_seq_read(&slot, &copy, sizeof copy, &slot.seq) == 1 && copy.updates == 7, "consistent read");

    static steady_events_t ev;
    steady_event_post(&ev, STEADY_ROLE_GUARD, STEADY_EV_PROC_RESTART, 2, 1234, 1, 5, "restart \"ai\"");
    steady_event_t e;
    CHECK(steady_event_get(&ev, 0, &e) == 1 && e.value2 == 1234, "event round trip");
    char buf[4096];
    CHECK(steady_event_json(buf, sizeof buf, &e) > 0 && strstr(buf, "\\\"") == NULL, "event JSON escapes quotes");

    steady_telem_t t;
    memset(&t, 0, sizeof t);
    t.origin = "test";
    steady_hist_t h;
    memset(&h, 0, sizeof h);
    for (uint32_t i = 0; i < 1000; i++)
        steady_hist_add(&h, 10000u + i * 50u);
    t.hist = &h;
    int n = steady_telem_json(buf, sizeof buf, &t);
    CHECK(n > 0 && buf[0] == '{' && buf[n - 2] == '}', "telemetry JSON");
    uint32_t p50 = steady_hist_percentile_ns(&h, 0.5);
    CHECK(p50 >= 30000 && p50 <= 40000, "p50 %u ns", p50);
}

/* With the real (in-process) AI and the hobby servo's 20 ms frame, the
 * predictor in charge must not flicker: a switch should mean something. */
static void test_source_stability(void)
{
    steady_clip_t clip;
    make_wandering_clip(&clip, 20000);
    static steady_sim_t s;
    for (int prof = 0; prof < STEADY_ACT_NPROFILES; prof++) {
        steady_sim_init(&s, &clip, prof, 5, 0.5f);
        int switches = 0, last = -1, ai_cycles = 0;
        for (int i = 0; i < 9000; i++) {
            steady_sim_step(&s);
            if (i < 3000)
                continue;
            if (last >= 0 && s.out.src != last)
                switches++;
            last = s.out.src;
            ai_cycles += s.out.src == STEADY_SRC_AI;
        }
        printf("  source stability (%s): %d switches in 12 s, AI in charge %d%%\n",
               STEADY_ACT_PROFILES[prof].name, switches, ai_cycles / 60);
        CHECK(switches <= 6, "predictor does not flicker (%s: %d switches)", STEADY_ACT_PROFILES[prof].name, switches);
    }
    steady_clip_free(&clip);
}

int main(void)
{
    printf("steady core tests (model: %s)\n", steady_ai_model_name());
    test_filters();
    test_frontend_response();
    test_wflc_tracks_and_predicts();
    test_actuator();
    test_soup();
    test_ai_view_checks();
    test_closed_loop();
    test_delay_formula();
    test_trust();
    test_source_stability();
    test_horizon_attack();
    test_safe_ramp();
    test_command_order();
    test_turncoat();
    test_watchdog();
    test_shm_helpers_and_json();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
