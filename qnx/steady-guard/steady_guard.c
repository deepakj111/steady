/*
 * steady-guard - starts and supervises steady-ctl and steady-ai.
 *
 * Priority 70: above anything an unprivileged process can reach (63), below
 * the sensor, the loop and the servo.
 *
 * It publishes the name "steady-guard" (name_attach). Each supervised
 * process opens it and says hello with its role, then keeps the connection
 * open. When that process dies, for any reason, including kill -9, the
 * kernel closes the connection and sends steady-guard a
 * _PULSE_CODE_DISCONNECT pulse at once. No polling, no heartbeat timeout.
 *
 * On a death it:
 *   - steady-ai:  first clears the AI's pid in /steady_guard, so steady-ctl
 *                 stops using the AI's slot in its next 2 ms cycle (the
 *                 guard never writes the slot itself), then restarts the AI
 *                 after RESTART_AI_MS with its own uid/gid (fork, setgroups,
 *                 setgid, setuid, exec);
 *   - steady-ctl: restarts it at once as root (meanwhile servo-sim's
 *                 watchdog has centred the spoon).
 * More than MAX_RESTARTS within WINDOW_S seconds: it stops restarting that
 * process and reports it (crash loop), rather than hide a real fault.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/wait.h>

#include "../lib/steady_qnx.h"
#include "../../common/steady_shm.h"
#include "../../common/steady_sync.h"

#define RESTART_AI_MS   200
#define RESTART_CTL_MS  0
#define MAX_RESTARTS    5
#define WINDOW_S        10
#define MAX_PEERS       16

typedef struct {
    int role;
    const char *name;
    const char *path;
    char prio_arg[8];
    int as_ai_user;
    pid_t pid;
    int64_t restart_at_ns;      /* 0 = no restart pending */
    int64_t window_start_ns;
    int restarts_in_window;
    uint32_t restarts_total;
    int given_up;
} child_t;

typedef struct { int scoid; int role; pid_t pid; } peer_t;

static child_t g_child[2];
static peer_t g_peer[MAX_PEERS];
static steady_events_t *g_ev;
static steady_guard_info_t *g_info;   /* /steady_guard: who is running, as WE know it */
static int g_launch = 1;   /* 0: supervise processes started by someone else */

static void event(uint32_t code, int v, int v2, const char *text)
{
    steady_event_post(g_ev, STEADY_ROLE_GUARD, code, v, v2, steady_now_ns(), 0, text);
}

static child_t *child_by_role(int role)
{
    for (int i = 0; i < 2; i++)
        if (g_child[i].role == role)
            return &g_child[i];
    return NULL;
}

/* Publish the supervised pids. steady-cmd (and through it the kill test and
 * the dashboard's kill button) asks here, never the AI's own slot. */
static void publish_pids(void)
{
    if (!g_info)
        return;
    for (int i = 0; i < 2; i++) {
        const child_t *c = &g_child[i];
        uint32_t pid = (c->pid > 0 && !c->restart_at_ns && !c->given_up) ? (uint32_t)c->pid : 0u;
        atomic_store_explicit(&g_info->pid[i], pid, memory_order_relaxed);
        atomic_store_explicit(&g_info->restarts[i], c->restarts_total, memory_order_relaxed);
    }
}

static pid_t launch(child_t *c)
{
    pid_t pid = fork();
    if (pid == 0) {
        /* the child's priority is set here, by the guard, before exec */
        steady_set_prio(atoi(c->prio_arg), c->as_ai_user ? SCHED_RR : SCHED_FIFO);
        if (c->as_ai_user) {
            /* firm limits first, so a hostile AI cannot exhaust the system
             * (threads at 63, memory, processes) and break our next fork */
            static const struct { int r; rlim_t v; } lim[] = {
                { RLIMIT_AS, 64u << 20 }, { RLIMIT_NTHR, 4 }, { RLIMIT_NPROC, 4 },
                { RLIMIT_NOFILE, 32 }, { RLIMIT_CORE, 0 },
            };
            for (unsigned i = 0; i < sizeof lim / sizeof lim[0]; i++) {
                struct rlimit rl = { lim[i].v, lim[i].v };
                if (setrlimit(lim[i].r, &rl) != 0)
                    dprintf(2, "steady-guard: rlimit %d for %s: %s\n", lim[i].r, c->name, strerror(errno));
            }
            gid_t g = STEADY_AI_GID;
            if (setgroups(1, &g) != 0 || setgid(STEADY_AI_GID) != 0 || setuid(STEADY_AI_UID) != 0) {
                dprintf(2, "steady-guard: cannot drop to uid %d for %s: %s\n",
                        STEADY_AI_UID, c->name, strerror(errno));
                _exit(126);   /* never run the AI as root */
            }
        }
        execl(c->path, c->name, "-p", c->prio_arg, (char *)NULL);
        dprintf(2, "steady-guard: cannot run %s: %s\n", c->path, strerror(errno));
        _exit(127);
    }
    if (pid > 0) {
        c->pid = pid;
        char t[48];
        snprintf(t, sizeof t, "%s started, pid %d", c->name, (int)pid);
        event(c->restarts_total ? STEADY_EV_PROC_RESTART : STEADY_EV_START, c->role, (int)pid, t);
        fprintf(stderr, "steady-guard: %s\n", t);
    }
    publish_pids();
    return pid;
}

/* The AI is gone: from now on the loop ignores whatever is in its slot. */
static void withdraw_ai(pid_t pid)
{
    uint32_t expect = (uint32_t)pid;
    if (g_info)
        atomic_compare_exchange_strong(&g_info->pid[1], &expect, 0u);
}

/* A supervised process is gone (disconnect pulse or reaped). */
static void on_death(int role, pid_t pid, const char *how)
{
    child_t *c = child_by_role(role);
    if (role == STEADY_ROLE_AI)
        withdraw_ai(pid);   /* first: the loop stops using the AI this cycle */
    if (c && (c->pid != pid || c->restart_at_ns))
        return;             /* already handled (pulse and reap both report it) */
    char t[48];
    snprintf(t, sizeof t, "%s died (%s)", c ? c->name : "process", how);
    event(STEADY_EV_PROC_DIED, role, (int)pid, t);
    fprintf(stderr, "steady-guard: %s, pid %d\n", t, (int)pid);
    if (!c || c->given_up)
        return;
    if (!g_launch)
        c->pid = 0;         /* not our child: nothing to reap */
    int64_t now = steady_now_ns();
    if (now - c->window_start_ns > (int64_t)WINDOW_S * 1000000000LL) {
        c->window_start_ns = now;
        c->restarts_in_window = 0;
    }
    if (++c->restarts_in_window > MAX_RESTARTS) {
        c->given_up = 1;
        snprintf(t, sizeof t, "%s crash loop: not restarting", c->name);
        event(STEADY_EV_PROC_DIED, role, -1, t);
        fprintf(stderr, "steady-guard: %s\n", t);
        publish_pids();
        return;
    }
    int ms = role == STEADY_ROLE_AI ? RESTART_AI_MS : RESTART_CTL_MS;
    c->restart_at_ns = now + (int64_t)ms * 1000000LL + 1;
    publish_pids();
}

static void housekeeping(void)
{
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (int i = 0; i < 2; i++) {
            child_t *c = &g_child[i];
            if (c->pid != pid)
                continue;
            if (!c->restart_at_ns) { /* died before saying hello, or no pulse seen */
                char how[16];
                if (WIFSIGNALED(status))
                    snprintf(how, sizeof how, "signal %d", WTERMSIG(status));
                else
                    snprintf(how, sizeof how, "exit %d", WEXITSTATUS(status));
                on_death(c->role, pid, how);
            }
            if (c->pid == pid)
                c->pid = 0;
        }
    }
    int64_t now = steady_now_ns();
    for (int i = 0; i < 2; i++) {
        child_t *c = &g_child[i];
        if (c->restart_at_ns && now >= c->restart_at_ns && c->pid == 0) {
            c->restart_at_ns = 0;
            c->restarts_total++;
            launch(c);
        }
    }
    publish_pids();
}

int main(int argc, char **argv)
{
    const char *bindir = "/data/steady/bin";
    int opt;
    while ((opt = getopt(argc, argv, "b:n")) != -1) {
        if (opt == 'b') bindir = optarg;
        else if (opt == 'n') g_launch = 0;
        else { fprintf(stderr, "usage: steady-guard [-b bindir] [-n (supervise only)]\n"); return 2; }
    }
    int err = steady_keep_off_cpu(steady_loop_cpu(), STEADY_CPU_SLOT_GUARD);   /* the loop owns its core */
    if (err)
        fprintf(stderr, "steady-guard: cpu: %s\n", strerror(err));
    static char ctl_path[256], ai_path[256];
    snprintf(ctl_path, sizeof ctl_path, "%s/steady-ctl", bindir);
    snprintf(ai_path, sizeof ai_path, "%s/steady-ai", bindir);
    g_child[0] = (child_t){ .role = STEADY_ROLE_CTL, .name = "steady-ctl", .path = ctl_path };
    g_child[1] = (child_t){ .role = STEADY_ROLE_AI, .name = "steady-ai", .path = ai_path, .as_ai_user = 1 };
    snprintf(g_child[0].prio_arg, sizeof g_child[0].prio_arg, "%d", STEADY_PRIO_CTL);
    snprintf(g_child[1].prio_arg, sizeof g_child[1].prio_arg, "%d", STEADY_PRIO_AI);

    g_ev = steady_shm_map(STEADY_SHM_EVENTS, sizeof *g_ev, 1, 1, 0644);
    g_info = steady_shm_map(STEADY_SHM_GUARD, sizeof *g_info, 1, 1, 0644);
    if (g_info) {
        memset(g_info, 0, sizeof *g_info);
        g_info->magic = STEADY_MAGIC_GUARD;
        g_info->version = STEADY_SHM_VERSION;
    }
    for (int i = 0; i < MAX_PEERS; i++)
        g_peer[i].scoid = -1;

    name_attach_t *att = name_attach(NULL, STEADY_GUARD_NAME, 0);
    if (!att) {
        perror("steady-guard: name_attach");
        return 1;
    }
    /* our own 10 ms tick, for reaping and delayed restarts: a process the
     * kernel has reported dead is reaped and restarted within one tick */
    int self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent tev;
    SIGEV_PULSE_INIT(&tev, self, STEADY_PRIO_GUARD, STEADY_PULSE_TIMER, 0);
    timer_t tid;
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_nsec = its.it_interval.tv_nsec = 10000000;
    if (self < 0 || timer_create(CLOCK_MONOTONIC, &tev, &tid) != 0 || timer_settime(tid, 0, &its, NULL) != 0)
        perror("steady-guard: timer (continuing)");
    err = steady_set_prio(STEADY_PRIO_GUARD, SCHED_FIFO);
    if (err)
        fprintf(stderr, "steady-guard: priority: %s\n", strerror(err));

    if (g_launch) {
        launch(&g_child[0]);
        /* the AI needs the slot that steady-ctl creates: give it a moment */
        usleep(300000);
        for (int t = 0; t < 3000; t += 50) {
            int fd = shm_open(STEADY_SHM_PRED, O_RDONLY, 0);
            if (fd >= 0) {
                close(fd);
                break;
            }
            usleep(50000);
        }
        launch(&g_child[1]);
    }

    for (;;) {
        union {
            struct _pulse pulse;
            uint16_t type;
            steady_hello_t hello;
            char raw[64];
        } msg;
        struct _msg_info info;
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);
        if (rcvid < 0)
            continue;
        if (rcvid == 0) {   /* pulse */
            if (msg.pulse.code == _PULSE_CODE_DISCONNECT) {
                int scoid = msg.pulse.scoid;
                for (int i = 0; i < MAX_PEERS; i++)
                    if (g_peer[i].scoid == scoid) {
                        on_death(g_peer[i].role, g_peer[i].pid, "kernel disconnect");
                        g_peer[i].scoid = -1;
                    }
                ConnectDetach(scoid);   /* release the server connection */
                housekeeping();         /* reap and restart now if it is already gone */
            } else if (msg.pulse.code == STEADY_PULSE_TIMER) {
                housekeeping();
            }
            continue;
        }
        if (msg.type == _IO_CONNECT) {   /* name_open() handshake */
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type > _IO_BASE && msg.type <= _IO_MAX) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        if (msg.type == STEADY_MSG_TYPE && info.msglen >= (_Ssize64t)sizeof msg.hello && msg.hello.subtype == 1) {
            /* trust the kernel's pid, not the message: when we launched the
             * children, a hello counts only from the child we started for
             * that role (an AI cannot claim to be the loop) */
            child_t *c = child_by_role(msg.hello.role);
            if (!c || (g_launch && c->pid != (pid_t)info.pid)) {
                MsgError(rcvid, EPERM);
                continue;
            }
            int placed = 0;
            for (int i = 0; i < MAX_PEERS && !placed; i++)
                if (g_peer[i].scoid < 0) {
                    g_peer[i] = (peer_t){ info.scoid, msg.hello.role, (pid_t)info.pid };
                    placed = 1;
                }
            if (!g_launch && c->pid == 0) {
                c->pid = (pid_t)info.pid;
                publish_pids();
            }
            MsgReply(rcvid, placed ? EOK : ENOSPC, NULL, 0);
            continue;
        }
        MsgError(rcvid, ENOSYS);
    }
}
