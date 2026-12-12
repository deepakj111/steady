/*
 * steady-hog - burns CPU on purpose, to show what priorities buy.
 *
 *   steady-hog [-p prio] [-t seconds] [-n threads] [-d duty%]
 *
 * Default: one SCHED_FIFO thread per CPU at priority 40, busy 90% of every
 * 10 ms, for 15 s. Every CPU is then nearly saturated, yet steady-ctl (60),
 * imu-sim (61) and servo-sim (59) keep their deadlines because they preempt
 * the hog. Everything below 40 (the AI, the shell) only runs in the gaps.
 * Lower steady-ctl below the hog (`steady-cmd prio 30`) and the deadline
 * misses appear at once. The 10% gaps keep the network stack and ssh alive,
 * and the hog exits on its own, so a mistake cannot lock up the target.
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

static int g_prio = 40, g_duty = 90;
static int64_t g_end_ns;
#define HOG_PERIOD_NS 10000000LL

static void *burn(void *arg)
{
    (void)arg;
    steady_set_prio(g_prio, SCHED_FIFO);
    volatile uint64_t x = 0;
    int64_t start = steady_now_ns();
    while (start < g_end_ns) {
        int64_t busy_until = start + HOG_PERIOD_NS * g_duty / 100;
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
    int secs = 15, threads = (int)_syspage_ptr->num_cpu, opt;
    while ((opt = getopt(argc, argv, "p:t:n:d:")) != -1) {
        if (opt == 'p') g_prio = atoi(optarg);
        else if (opt == 't') secs = atoi(optarg);
        else if (opt == 'n') threads = atoi(optarg);
        else if (opt == 'd') g_duty = atoi(optarg);
        else { fprintf(stderr, "usage: steady-hog [-p prio] [-t seconds] [-n threads] [-d duty%%]\n"); return 2; }
    }
    if (secs < 1 || secs > 120 || threads < 1 || threads > 64 || g_prio < 1 || g_prio > 63 ||
        g_duty < 1 || g_duty > 95) {
        fprintf(stderr, "steady-hog: limits are 1..120 s, 1..64 threads, priority 1..63, duty 1..95%%\n");
        return 2;
    }
    printf("steady-hog: %d thread(s) at priority %d, %d%% busy, for %d s\n", threads, g_prio, g_duty, secs);
    fflush(stdout);
    g_end_ns = steady_now_ns() + (int64_t)secs * 1000000000LL;
    pthread_t tid[64];
    for (int i = 0; i < threads; i++)
        pthread_create(&tid[i], NULL, burn, NULL);
    for (int i = 0; i < threads; i++)
        pthread_join(tid[i], NULL);
    printf("steady-hog: done\n");
    return 0;
}
