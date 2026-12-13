/*
 * steady_hostsim.c - the Steady core on Linux, for development, CI and
 * evaluation. NOT the product: on QNX the same core runs split across six
 * processes with real priorities. Numbers from here are model numbers
 * (tremor reduction, spills); timing numbers only ever come from QNX.
 *
 *   steady-hostsim --clip FILE [--mode M] [--profile P] [--seconds S]
 *                  [--delay-ms D] [--ai-fault F] [--json]     batch run
 *   steady-hostsim --clip FILE --sweep                        delay sweep CSV
 *   steady-hostsim --clip FILE --dump-ai OUT.csv               AI parity dump
 *   steady-hostsim --serve [PORT] --clips DIR                  live, 500 Hz
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <dirent.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../../core/sim.h"
#include "../../core/telemetry.h"
#include "../../common/steady_sync.h"

#define MAX_CLIPS 32
#define MAX_CLIENTS 8

static const char *mode_names[] = { "auto", "none", "wflc", "ai", "nopred", "oracle" };
static const char *fault_names[] = { "normal", "wild", "frozen", "late", "nan", "hog", "invert" };

static int lookup(const char *s, const char **names, int n)
{
    for (int i = 0; i < n; i++)
        if (strcmp(s, names[i]) == 0)
            return i;
    return -1;
}

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* ------------------------------------------------------------------ */
/* batch                                                               */
/* ------------------------------------------------------------------ */
typedef struct {
    int mode, profile, seconds, delay_ms, fault, json, kill_every_s;
    uint64_t seed;
    float noise;
    int no_ai;   /* baseline: the same loop and gate, with no AI at all */
} batch_opts_t;

static void run_batch(const steady_clip_t *clip, const batch_opts_t *o, steady_world_t *w_out,
                      steady_sim_t *s)
{
    steady_sim_init(s, clip, o->profile, o->seed, o->noise);
    s->set.mode = o->mode;
    s->set.extra_delay_samples = o->delay_ms / 2;
    s->ai_fault = o->fault;
    if (o->no_ai)
        s->ai_enabled = 0;
    const int warm = 3 * STEADY_RATE_HZ;
    /* seconds 0: one pass over the clip, no looping (the evaluation protocol:
     * a looped clip would be scored on data the filters have already seen,
     * across an artificial seam) */
    const int total = o->seconds > 0 ? o->seconds * STEADY_RATE_HZ + warm : (int)clip->n;
    for (int i = 0; i < total; i++) {
        if (i == warm) {
            steady_world_reset_counters(&s->world);
            memset(s->src_count, 0, sizeof s->src_count);
            s->switches = 0;
        }
        if (o->kill_every_s > 0 && i > warm && (i - warm) % (o->kill_every_s * STEADY_RATE_HZ) == 0)
            steady_sim_kill_ai(s, 100);   /* dead for 200 ms, then restarted */
        steady_sim_step(s);
    }
    steady_world_export(&s->world, w_out);
}

static void print_batch(const steady_clip_t *clip, const batch_opts_t *o, const steady_world_t *w,
                        const steady_sim_t *s)
{
    double n = 0;
    for (int i = 0; i < 6; i++)
        n += (double)s->src_count[i];
    double min = w->minutes > 0 ? w->minutes : 1e-9;
    double steps = s->world.steps_since_reset ? (double)s->world.steps_since_reset : 1.0;
    if (o->json) {
        printf("{\"clip\":\"%s\",\"mode\":\"%s\",\"profile\":\"%s\",\"delay_ms\":%d,\"ai_fault\":\"%s\","
               "\"model\":\"%s\",\"seconds\":%.2f,\"reduction\":%.4f,\"reduction_4s\":%.4f,"
               "\"rms_tremor\":%.4f,\"rms_residual\":%.4f,"
               "\"spills_plain\":%u,\"spills_steady\":%u,\"spm_plain\":%.2f,\"spm_steady\":%.2f,"
               "\"share_ai\":%.4f,\"share_wflc\":%.4f,\"switches\":%llu,\"ai_restarts\":%u}\n",
               clip->label, mode_names[o->mode], STEADY_ACT_PROFILES[o->profile].name, o->delay_ms,
               fault_names[o->fault], steady_ai_model_name(), min * 60.0, steady_world_reduction_total(&s->world),
               w->reduction, sqrt(s->world.sum_trem / steps), sqrt(s->world.sum_res / steps), w->spills_plain, w->spills_steady, w->spills_plain / min,
               w->spills_steady / min, n ? s->src_count[STEADY_SRC_AI] / n : 0.0,
               n ? s->src_count[STEADY_SRC_WFLC] / n : 0.0, (unsigned long long)s->switches,
               s->ai_restarts);
    } else {
        printf("clip %-32s mode %-6s profile %-7s delay %2d ms: reduction %5.1f%%  "
               "spills/min plain %6.1f steady %6.1f  AI share %4.1f%%\n",
               clip->label, mode_names[o->mode], STEADY_ACT_PROFILES[o->profile].name, o->delay_ms,
               100.0 * steady_world_reduction_total(&s->world), w->spills_plain / min, w->spills_steady / min,
               n ? 100.0 * s->src_count[STEADY_SRC_AI] / n : 0.0);
    }
}

/* ------------------------------------------------------------------ */
/* AI parity dump: C front end + network, for tests/test_parity.py     */
/* ------------------------------------------------------------------ */
static int dump_ai(const steady_clip_t *clip, const char *path, int seconds)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return 1;
    steady_imu_model_t imu;
    steady_imu_model_init(&imu, clip, 1, 0.0f);   /* no noise: deterministic */
    steady_frontend_t fe;
    steady_frontend_init(&fe);
    steady_ai_input_t in;
    steady_ai_input_reset(&in);
    fprintf(f, "k,dec0,dec1");
    for (int a = 0; a < STEADY_AXES; a++)
        for (int h = 0; h < STEADY_AI_NH; h++)
            fprintf(f, ",p%d_%d", a, h);
    fprintf(f, "\n");
    for (uint64_t k = 0; k < (uint64_t)seconds * STEADY_RATE_HZ; k++) {
        float g[2], hd[2], tr[2], pred[STEADY_AXES][STEADY_AI_NH];
        steady_imu_model_sample(&imu, k, g, hd, tr);
        if (!steady_frontend_push(&fe, k, g))
            continue;
        steady_ai_input_push(&in, fe.dec);
        int ok = steady_ai_infer(&in, pred) == 0;
        fprintf(f, "%llu,%.9g,%.9g", (unsigned long long)k, fe.dec[0], fe.dec[1]);
        for (int a = 0; a < STEADY_AXES; a++)
            for (int h = 0; h < STEADY_AI_NH; h++)
                fprintf(f, ",%.9g", ok ? pred[a][h] : 0.0f);
        fprintf(f, "\n");
    }
    fclose(f);
    return 0;
}

/* ------------------------------------------------------------------ */
/* live server                                                         */
/* ------------------------------------------------------------------ */
typedef struct { int fd; char buf[256]; size_t len; } client_t;

static volatile sig_atomic_t g_stop;
static void on_sig(int sig) { (void)sig; g_stop = 1; }

static int load_clips(const char *dir, steady_clip_t *clips, int max)
{
    struct dirent **list;
    int n = scandir(dir, &list, NULL, alphasort), got = 0;
    for (int i = 0; i < n; i++) {
        const char *nm = list[i]->d_name;
        size_t l = strlen(nm);
        if (got < max && l > 4 && strcmp(nm + l - 4, ".stc") == 0) {
            char path[1024];
            snprintf(path, sizeof path, "%s/%s", dir, nm);
            if (steady_clip_load(path, &clips[got]) == 0)
                got++;
            else
                fprintf(stderr, "skip %s: not a valid clip\n", path);
        }
        free(list[i]);
    }
    if (n >= 0)
        free(list);
    return got;
}

static void broadcast(client_t *cl, const char *line, size_t n)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (cl[i].fd < 0)
            continue;
        ssize_t r = send(cl[i].fd, line, n, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            close(cl[i].fd);
            cl[i].fd = -1;
        }
    }
}

typedef struct {
    steady_sim_t *s;
    steady_clip_t *clips;
    int nclips, clip;
    steady_events_t *ev;
} live_t;

static void post(live_t *L, uint32_t src, uint32_t code, int v, int v2, const char *text)
{
    steady_event_post(L->ev, src, code, v, v2, now_ns(), L->s->k, text);
}

static void handle_cmd(live_t *L, char *line)
{
    char a[32] = "", b[32] = "";
    if (sscanf(line, "%31s %31s", a, b) < 1)
        return;
    steady_sim_t *s = L->s;
    char msg[48];
    int v;
    if (!strcmp(a, "profile") && (v = lookup(b, (const char *[]){ "hobby", "digital" }, 2)) >= 0) {
        steady_sim_set_profile(s, v);
        snprintf(msg, sizeof msg, "actuator profile %s", b);
    } else if (!strcmp(a, "clip")) {
        L->clip = (atoi(b) % L->nclips + L->nclips) % L->nclips;
        steady_sim_set_clip(s, &L->clips[L->clip]);
        snprintf(msg, sizeof msg, "clip %s", L->clips[L->clip].label);
    } else if (!strcmp(a, "delay")) {
        v = atoi(b);
        if (v < 0) v = 0;
        if (v > 2 * STEADY_MAX_EXTRA_DELAY_SAMPLES) v = 2 * STEADY_MAX_EXTRA_DELAY_SAMPLES;
        s->set.extra_delay_samples = v / 2;
        snprintf(msg, sizeof msg, "uncompensated delay %d ms", v);
    } else if (!strcmp(a, "mode") && (v = lookup(b, mode_names, 6)) >= 0) {
        s->set.mode = v;
        snprintf(msg, sizeof msg, "predictor mode %s", b);
    } else if (!strcmp(a, "ai") && !strcmp(b, "kill")) {
        steady_sim_kill_ai(s, 150);
        post(L, STEADY_ROLE_GUARD, STEADY_EV_PROC_DIED, STEADY_ROLE_AI, 0, "steady-ai died (simulated)");
        return;
    } else if (!strcmp(a, "ai") && (v = lookup(b, fault_names, 7)) >= 0) {
        s->ai_fault = v;
        snprintf(msg, sizeof msg, "AI fault mode %s", b);
    } else if (!strcmp(a, "reset")) {
        steady_world_reset_counters(&s->world);
        snprintf(msg, sizeof msg, "counters reset");
    } else {
        snprintf(msg, sizeof msg, "n/a in hostsim: %.30s", a);
    }
    post(L, STEADY_ROLE_TAP, STEADY_EV_SETTING, 0, 0, msg);
}

static int serve(int port, steady_clip_t *clips, int nclips)
{
    static steady_sim_t s;
    static steady_events_t ev;
    live_t L = { &s, clips, nclips, 0, &ev };
    steady_sim_init(&s, &clips[0], STEADY_ACT_HOBBY, 42, 0.5f);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port),
                              .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    if (bind(lfd, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(lfd, 4) < 0) {
        perror("bind/listen");
        return 1;
    }
    fcntl(lfd, F_SETFL, O_NONBLOCK);
    client_t cl[MAX_CLIENTS];
    for (int i = 0; i < MAX_CLIENTS; i++)
        cl[i].fd = -1;
    fprintf(stderr, "steady-hostsim: %d clip(s), telemetry on 127.0.0.1:%d (host simulator, not QNX)\n",
            nclips, port);

    steady_hist_t hist;
    memset(&hist, 0, sizeof hist);
    uint32_t ev_read = 0, telem_n = 0;
    int last_src = -1;
    uint32_t last_restarts = 0;
    int64_t next = now_ns();
    char line[8192];
    post(&L, STEADY_ROLE_TAP, STEADY_EV_START, 0, 0, "host simulator started");

    while (!g_stop) {
        next += STEADY_PERIOD_NS;
        struct timespec ts = { (time_t)(next / 1000000000LL), (long)(next % 1000000000LL) };
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
        int64_t woke = now_ns();
        uint32_t lat = woke > next ? (uint32_t)(woke - next) : 0;
        steady_hist_add(&hist, lat);
        if (woke - next > 100 * STEADY_PERIOD_NS)
            next = woke;   /* resync after a suspend */

        steady_sim_step(&s);
        int src = s.out.src;
        if (src != last_src) {
            char t[48];
            snprintf(t, sizeof t, "%s in charge: %s", steady_src_name(src), steady_reason_name(s.out.reason));
            post(&L, STEADY_ROLE_CTL, STEADY_EV_SRC_SWITCH, src, s.out.reason, t);
            last_src = src;
        }
        if (s.ai_restarts != last_restarts) {
            last_restarts = s.ai_restarts;
            post(&L, STEADY_ROLE_GUARD, STEADY_EV_PROC_RESTART, STEADY_ROLE_AI, 0, "steady-ai restarted (simulated)");
        }

        if (s.k % 10 != 0)
            continue;   /* telemetry and I/O at 50 Hz */

        int nfd;
        while ((nfd = accept(lfd, NULL, NULL)) >= 0) {
            fcntl(nfd, F_SETFL, O_NONBLOCK);
            int placed = 0;
            for (int i = 0; i < MAX_CLIENTS && !placed; i++)
                if (cl[i].fd < 0) {
                    cl[i].fd = nfd;
                    cl[i].len = 0;
                    placed = 1;
                }
            if (!placed)
                close(nfd);
        }
        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (cl[i].fd < 0)
                continue;
            ssize_t r = recv(cl[i].fd, cl[i].buf + cl[i].len, sizeof cl[i].buf - 1 - cl[i].len, MSG_DONTWAIT);
            if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                close(cl[i].fd);
                cl[i].fd = -1;
                continue;
            }
            if (r > 0) {
                cl[i].len += (size_t)r;
                cl[i].buf[cl[i].len] = '\0';
                char *nl;
                while ((nl = strchr(cl[i].buf, '\n')) != NULL) {
                    *nl = '\0';
                    handle_cmd(&L, cl[i].buf);
                    size_t used = (size_t)(nl - cl[i].buf) + 1;
                    memmove(cl[i].buf, nl + 1, cl[i].len - used + 1);
                    cl[i].len -= used;
                }
                if (cl[i].len >= sizeof cl[i].buf - 1)
                    cl[i].len = 0;   /* overlong line: drop it */
            }
        }

        steady_telem_t t;
        memset(&t, 0, sizeof t);
        t.origin = "hostsim";
        t.t_ns = woke;
        t.k = s.k;
        steady_world_export(&s.world, &t.world);
        memcpy(t.world.clip_label, clips[L.clip].label, sizeof t.world.clip_label - 1);
        t.world.clip_label[sizeof t.world.clip_label - 1] = '\0';
        t.src = s.out.src;
        t.reason = s.out.reason;
        t.horizon_ms = s.out.horizon_ms;
        t.wflc_hz = s.out.wflc_hz;
        t.err_ai = s.out.err_ai;
        t.err_wflc = s.out.err_wflc;
        memcpy(t.pred_deg, s.out.pred_deg, sizeof t.pred_deg);
        memcpy(t.cmd_deg, s.out.cmd_deg, sizeof t.cmd_deg);
        t.ai_age_samples = s.out.ai_age_samples;
        t.cycles = s.k;
        t.misses = 0;
        t.wake_p50_ns = steady_hist_percentile_ns(&hist, 0.5);
        t.wake_p99_ns = steady_hist_percentile_ns(&hist, 0.99);
        t.wake_max_ns = hist.max_ns;
        t.ai_alive = s.ai_enabled && s.k >= s.ai_dead_until;
        t.ai_updates = s.ai_updates;
        t.ai_model_id = steady_ai_model_id();
        t.mode = (uint32_t)s.set.mode;
        t.ai_fault = (uint32_t)s.ai_fault;
        t.extra_delay_ms = (uint32_t)s.set.extra_delay_samples * 2u;
        t.ctl_prio = STEADY_PRIO_CTL;
        t.clip = (uint32_t)L.clip;
        if (++telem_n % 50 == 0)
            t.hist = &hist;
        int n = steady_telem_json(line, sizeof line, &t);
        if (n > 0)
            broadcast(cl, line, (size_t)n);

        steady_event_t e;
        uint32_t tk = atomic_load(&ev.ticket);
        while (ev_read < tk) {
            if (steady_event_get(&ev, ev_read, &e) && (n = steady_event_json(line, sizeof line, &e)) > 0)
                broadcast(cl, line, (size_t)n);
            ev_read++;
        }
    }
    close(lfd);
    return 0;
}

/* ------------------------------------------------------------------ */
static void usage(void)
{
    fprintf(stderr,
            "usage: steady-hostsim --clip FILE [--mode auto|none|wflc|ai|nopred|oracle]\n"
            "         [--profile hobby|digital] [--seconds N] [--delay-ms D] [--seed S]\n"
            "         [--ai-fault normal|wild|frozen|late|nan|invert] [--kill-ai-every S] [--no-ai] [--json]\n"
            "       steady-hostsim --clip FILE --sweep\n"
            "       steady-hostsim --clip FILE --dump-ai OUT.csv\n"
            "       steady-hostsim --serve [PORT] --clips DIR\n");
}

int main(int argc, char **argv)
{
    const char *clip_path = NULL, *clips_dir = NULL, *dump = NULL;
    batch_opts_t o = { STEADY_MODE_AUTO, STEADY_ACT_HOBBY, 30, 0, 0, 0, 0, 42, 0.5f, 0 };
    int sweep = 0, port = -1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--clip") && v) { clip_path = v; i++; }
        else if (!strcmp(a, "--clips") && v) { clips_dir = v; i++; }
        else if (!strcmp(a, "--mode") && v) { o.mode = lookup(v, mode_names, 6); i++; }
        else if (!strcmp(a, "--profile") && v) { o.profile = lookup(v, (const char *[]){ "hobby", "digital" }, 2); i++; }
        else if (!strcmp(a, "--seconds") && v) { o.seconds = atoi(v); i++; }
        else if (!strcmp(a, "--delay-ms") && v) { o.delay_ms = atoi(v); i++; }
        else if (!strcmp(a, "--seed") && v) { o.seed = strtoull(v, NULL, 10); i++; }
        else if (!strcmp(a, "--noise") && v) { o.noise = (float)atof(v); i++; }
        else if (!strcmp(a, "--ai-fault") && v) { o.fault = lookup(v, fault_names, 7); i++; }
        else if (!strcmp(a, "--kill-ai-every") && v) { o.kill_every_s = atoi(v); i++; }
        else if (!strcmp(a, "--json")) o.json = 1;
        else if (!strcmp(a, "--no-ai")) o.no_ai = 1;
        else if (!strcmp(a, "--sweep")) sweep = 1;
        else if (!strcmp(a, "--dump-ai") && v) { dump = v; i++; }
        else if (!strcmp(a, "--serve")) {
            port = STEADY_TELEMETRY_PORT;
            if (v && v[0] != '-') { port = atoi(v); i++; }
        } else { usage(); return 2; }
    }
    if (o.mode < 0 || o.profile < 0 || o.fault < 0 || o.seconds < 0) {
        usage();
        return 2;
    }

    if (port > 0) {
        static steady_clip_t clips[MAX_CLIPS];
        int n = clips_dir ? load_clips(clips_dir, clips, MAX_CLIPS) : 0;
        if (n == 0 && clip_path && steady_clip_load(clip_path, &clips[0]) == 0)
            n = 1;
        if (n == 0) {
            fprintf(stderr, "no clips: pass --clips DIR or --clip FILE\n");
            return 1;
        }
        signal(SIGINT, on_sig);
        signal(SIGTERM, on_sig);
        return serve(port, clips, n);
    }

    if (!clip_path) {
        usage();
        return 2;
    }
    steady_clip_t clip;
    if (steady_clip_load(clip_path, &clip) != 0) {
        fprintf(stderr, "cannot load clip %s\n", clip_path);
        return 1;
    }
    if (dump)
        return dump_ai(&clip, dump, o.seconds);

    static steady_sim_t s;
    steady_world_t w;
    if (sweep) {
        printf("delay_ms,mode,reduction,residual,spm_plain,spm_steady\n");
        int modes[2] = { STEADY_MODE_ORACLE, o.mode == STEADY_MODE_ORACLE ? STEADY_MODE_AUTO : o.mode };
        for (int m = 0; m < 2; m++)
            for (int d = 0; d <= 40; d += 4) {
                batch_opts_t q = o;
                q.mode = modes[m];
                q.delay_ms = d;
                run_batch(&clip, &q, &w, &s);
                double min = w.minutes > 0 ? w.minutes : 1e-9;
                double red = steady_world_reduction_total(&s.world);
                printf("%d,%s,%.4f,%.4f,%.2f,%.2f\n", d, mode_names[q.mode], red, 1.0 - red,
                       w.spills_plain / min, w.spills_steady / min);
            }
        return 0;
    }
    run_batch(&clip, &o, &w, &s);
    print_batch(&clip, &o, &w, &s);
    steady_clip_free(&clip);
    return 0;
}
