/*
 * steady-hog - burns CPU on purpose, to show what priorities buy.
 *
 *   steady-hog [-p prio] [-t seconds] [-n threads] [-d duty%] [-c cpu|loop]
 *
 * Default: one SCHED_FIFO thread per CPU at priority 40, busy 90% of every
 * 10 ms, for 15 s. With -c, the first thread is pinned to that CPU (or to
 * the loop's own CPU, "loop") and is busy 100% of the time: a runaway on
 * the real-time core. steady-ctl (100), imu-sim (101) and servo-sim (99)
 * preempt it and keep their deadlines. Lower steady-ctl below the hog
 * (`steady-cmd prio 30`) and the loop gets no CPU at all: the servo's
 * watchdog centres the spoon and the soup spills. The other CPUs keep 10%
 * gaps, so the network stack, ssh and the dashboard stay alive, and the
 * hog exits on its own, so a mistake cannot lock up the target.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/syspage.h>

#include "../lib/steady_qnx.h"

static int g_prio = STEADY_PRIO_HOG, g_duty = 90;
static int64_t g_end_ns;
#define HOG_PERIOD_NS 10000000LL

static void *burn(void *arg)
{
    int cpu = (int)(intptr_t)arg;   /* -1: not pinned, duty g_duty; else pinned, 100% */
    int duty = g_duty;
    if (cpu >= 0) {
        int err = steady_pin_to_cpu(cpu);
        if (err)
            fprintf(stderr, "steady-hog: cannot pin to CPU %d: %s\n", cpu, strerror(err));
        duty = 100;
    }
    steady_set_prio(g_prio, SCHED_FIFO);
    volatile uint64_t x = 0;
    int64_t start = steady_now_ns();
    while (start < g_end_ns) {
        int64_t busy_until = start + HOG_PERIOD_NS * duty / 100;
        while (steady_now_ns() < busy_until)
            for (int i = 0; i < 1000; i++)
                x += (uint64_t)i;
        start += HOG_PERIOD_NS;
        struct timespec ts = { (time_t)(start / 1000000000LL), (long)(start % 1000000000LL) };
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    int secs = 15, threads = (int)_syspage_ptr->num_cpu, hot = -1, opt;
    while ((opt = getopt(argc, argv, "p:t:n:d:c:")) != -1) {
        if (opt == 'p') g_prio = atoi(optarg);
        else if (opt == 't') secs = atoi(optarg);
        else if (opt == 'n') threads = atoi(optarg);
        else if (opt == 'd') g_duty = atoi(optarg);
        else if (opt == 'c') hot = strcmp(optarg, "loop") == 0 ? steady_loop_cpu() : atoi(optarg);
        else {
            fprintf(stderr, "usage: steady-hog [-p prio] [-t seconds] [-n threads] [-d duty%%] [-c cpu|loop]\n");
            return 2;
        }
    }
    if (secs < 1 || secs > 120 || threads < 1 || threads > 64 || g_prio < 1 || g_prio > STEADY_PRIO_UNPRIV_MAX ||
        g_duty < 1 || g_duty > 95 || hot >= (int)_syspage_ptr->num_cpu) {
        fprintf(stderr, "steady-hog: limits are 1..120 s, 1..64 threads, priority 1..63, duty 1..95%%, "
                        "an existing CPU\n");
        return 2;
    }
    if (hot >= 0)
        printf("steady-hog: %d thread(s) at priority %d for %d s: CPU %d 100%% busy, the rest %d%%\n", threads,
               g_prio, secs, hot, g_duty);
    else
        printf("steady-hog: %d thread(s) at priority %d, %d%% busy, for %d s\n", threads, g_prio, g_duty, secs);
    fflush(stdout);
    g_end_ns = steady_now_ns() + (int64_t)secs * 1000000000LL;
    pthread_t tid[64];
    for (int i = 0; i < threads; i++)
        pthread_create(&tid[i], NULL, burn, (void *)(intptr_t)(i == 0 ? hot : -1));
    for (int i = 0; i < threads; i++)
        pthread_join(tid[i], NULL);
    printf("steady-hog: done\n");
    return 0;
}
