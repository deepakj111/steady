/*
 * wake.c - codelab step 8: your own real-time client of /dev/imu0.
 *
 * Subscribes to the sensor with a registered pulse, wakes on every sample,
 * and prints its own wake-up delay (the instant the sample was due -> this
 * thread running) once a second. Run it at different priorities, with and
 * without steady-hog, and watch what the priority buys you.
 *
 *   qcc -Vgcc_ntox86_64 -std=gnu11 -O2 -Wall -D_QNX_SOURCE -I. codelab/wake.c -o build/wake
 *   scp build/wake root@$IP:/data/steady/bin/
 *   /data/steady/bin/wake 50        # on the target, with Steady running
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <devctl.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#include "common/steady_config.h"
#include "common/steady_shm.h"
#include "qnx/lib/steady_qnx.h"

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

int main(int argc, char **argv)
{
    int prio = argc > 1 ? atoi(argv[1]) : 50;
    struct sched_param sp = { .sched_priority = prio };
    int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (err)   /* 64 and above need PROCMGR_AID_PRIORITY: try it as a normal user */
        fprintf(stderr, "wake: priority %d: %s\n", prio, strerror(err));

    /* 1. the samples themselves: a read-only view of imu-sim's ring */
    int shm = shm_open(STEADY_SHM_IMU, O_RDONLY, 0);
    const steady_imu_ring_t *imu =
        shm < 0 ? MAP_FAILED : mmap(NULL, sizeof *imu, PROT_READ, MAP_SHARED, shm, 0);
    /* 2. the device, and a private channel to be woken on */
    int fd = open(STEADY_DEV_IMU, O_RDONLY);
    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int self = chid < 0 ? -1 : ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (imu == MAP_FAILED || fd < 0 || self < 0) {
        perror("wake: is Steady running? (sh /data/steady/run-demo.sh)");
        return 1;
    }
    /* 3. the pulse we want, registered so that only /dev/imu0 may send it */
    steady_imu_subscribe_t sub;
    memset(&sub, 0, sizeof sub);
    SIGEV_PULSE_INIT(&sub.ev, self, prio, STEADY_PULSE_SAMPLE, 0);
    if (MsgRegisterEvent(&sub.ev, fd) != 0) {
        perror("wake: MsgRegisterEvent");
        return 1;
    }
    sub.decimation = 1;   /* every sample */
    err = devctl(fd, DCMD_STEADY_IMU_SUBSCRIBE, &sub, sizeof sub, NULL);
    if (err) {
        fprintf(stderr, "wake: subscribe: %s\n", strerror(err));
        return 1;
    }
    printf("wake: priority %d, woken by /dev/imu0 every 2 ms\n", prio);

    /* 4. the loop: one wait, one read, one measurement */
    int64_t sum = 0, max = 0;
    int n = 0, late = 0;
    for (;;) {
        struct _pulse p;
        if (MsgReceive(chid, &p, sizeof p, NULL) != 0)
            continue;
        const int64_t t = now_ns();
        uint64_t wi = atomic_load_explicit(&imu->write_index, memory_order_acquire);
        const steady_imu_sample_t *s = &imu->s[(wi - 1) % STEADY_IMU_RING];
        int64_t d = t - s->t_ns;   /* due -> running */
        sum += d;
        if (d > max)
            max = d;
        if (d > 1000000)
            late++;
        if (++n == 500) {   /* once a second */
            printf("wake-up delay: mean %4lld us, max %5lld us, over 1 ms: %3d of 500\n",
                   (long long)(sum / n / 1000), (long long)(max / 1000), late);
            fflush(stdout);
            sum = max = 0;
            n = late = 0;
        }
    }
}
