/*
 * steady_qnx.c - see steady_qnx.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "steady_qnx.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <sys/trace.h>
#include <sys/dispatch.h>
#include <time.h>
#include <unistd.h>

int steady_set_prio(int prio, int policy)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = prio;
    return pthread_setschedparam(pthread_self(), policy, &sp);
}

int steady_lock_memory(size_t stack_bytes)
{
    /* No page fault may land inside a control cycle: lock everything now
     * and touch the stack we will use, so it is already mapped. */
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
        return -1;
    volatile unsigned char *p = __builtin_alloca(stack_bytes);
    for (size_t i = 0; i < stack_bytes; i += 512)
        p[i] = 0;
    return 0;
}

int64_t steady_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

uint64_t steady_cycles(void)
{
    return ClockCycles();
}

uint64_t steady_cycles_to_ns(uint64_t cycles)
{
    static uint64_t cps;
    if (cps == 0)
        cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    /* split to avoid overflow for large values */
    return (cycles / cps) * 1000000000ull + ((cycles % cps) * 1000000000ull) / cps;
}

uint32_t steady_tick_ns(void)
{
    struct _clockperiod cp;
    if (ClockPeriod(CLOCK_REALTIME, NULL, &cp, 0) != 0)
        return 0;
    return cp.nsec;
}

void *steady_shm_create_sealed(const char *name, size_t size, gid_t gid, mode_t mode)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        int fd = shm_open(name, O_RDWR | O_CREAT, mode);
        if (fd < 0)
            return NULL;
        struct stat st;
        if (fstat(fd, &st) != 0) {
            close(fd);
            return NULL;
        }
        if (st.st_size == 0 && st.st_uid == geteuid()) {   /* new: size it and seal it */
            if (shm_ctl(fd, SHMCTL_ANON | SHMCTL_SEAL, 0, size) != 0 || fchown(fd, 0, gid) != 0 ||
                fchmod(fd, mode) != 0) {
                close(fd);
                shm_unlink(name);
                return NULL;
            }
        } else if (st.st_uid != 0 || (size_t)st.st_size < size) {   /* not ours: replace it */
            close(fd);
            shm_unlink(name);
            continue;
        }
        void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        return p == MAP_FAILED ? NULL : p;
    }
    errno = EEXIST;
    return NULL;
}

/* Only root-owned objects are trusted. /dev/shmem is world-writable (with
 * the sticky bit), so anyone could create "/steady_cmd" before Steady
 * starts: a reader that took such an object would obey settings, samples or
 * sizes chosen by whoever made it. */
static int shm_trusted(int fd, size_t size)
{
    struct stat st;
    return fstat(fd, &st) == 0 && st.st_uid == 0 && (size_t)st.st_size >= size;
}

void *steady_shm_map(const char *name, size_t size, int create, int writable, mode_t mode)
{
    int fd = -1;
    if (create) {
        /* Create it ourselves (O_EXCL) or reuse one that root made. A
         * squatter's object is removed and the race retried a few times;
         * if we still cannot own it, fail closed. */
        for (int attempt = 0; attempt < 4 && fd < 0; attempt++) {
            fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, mode);
            if (fd >= 0) {
                if (fchmod(fd, mode) != 0 || ftruncate(fd, (off_t)size) != 0) {
                    close(fd);
                    shm_unlink(name);
                    return NULL;
                }
                break;
            }
            if (errno != EEXIST)
                return NULL;
            fd = shm_open(name, O_RDWR, 0);
            if (fd >= 0 && !shm_trusted(fd, size)) {
                close(fd);
                fd = -1;
                shm_unlink(name);   /* not ours: remove it and try again */
            }
        }
        if (fd < 0) {
            errno = EEXIST;
            return NULL;
        }
    } else {
        fd = shm_open(name, writable ? O_RDWR : O_RDONLY, 0);
        if (fd < 0)
            return NULL;
        if (!shm_trusted(fd, size)) {
            close(fd);
            errno = EPERM;
            return NULL;
        }
    }
    void *p = mmap(NULL, size, PROT_READ | (writable ? PROT_WRITE : 0), MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? NULL : p;
}

void *steady_shm_wait(const char *name, size_t size, int writable, int timeout_ms)
{
    for (int t = 0; t <= timeout_ms; t += 50) {
        int fd = shm_open(name, writable ? O_RDWR : O_RDONLY, 0);
        if (fd >= 0) {
            int ok = shm_trusted(fd, size);
            close(fd);
            if (ok)
                return steady_shm_map(name, size, 0, writable, 0);
        }
        usleep(50000);
    }
    errno = ETIMEDOUT;
    return NULL;
}

int steady_loop_cpu(void)
{
    int n = _syspage_ptr->num_cpu;
    return n > 1 ? n - 1 : 0;
}

int steady_pin_to_cpu(int cpu)
{
    if (cpu < 0 || cpu >= 32)
        return EINVAL;
    if (ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << cpu)) == -1)
        return errno;
    return EOK;
}

int steady_keep_off_cpu(int cpu, int slot)
{
    const int n = _syspage_ptr->num_cpu;
    if (n <= 1 || n > 32 || cpu < 0 || cpu >= n || slot < 0)
        return EOK;   /* one CPU: nothing to keep off */
    /* QNX 8.0 takes a runmask only if it is one CPU, every CPU, or a
     * scheduling cluster defined at boot. "Every CPU but the loop's" is none
     * of these on a default image (ThreadCtl fails with EINVAL), so each
     * helper gets one CPU of its own instead: never the loop's. */
    int target = slot % (n - 1);
    if (target >= cpu)
        target++;
    return steady_pin_to_cpu(target);
}

int steady_open_wait(const char *path, int flags, int timeout_ms)
{
    for (int t = 0; t <= timeout_ms; t += 50) {
        int fd = open(path, flags);
        if (fd >= 0 || errno == EACCES || errno == EPERM)
            return fd;
        usleep(50000);
    }
    return -1;
}

int steady_guard_hello(int role)
{
    int coid = name_open(STEADY_GUARD_NAME, 0);
    if (coid < 0)
        return -1;
    steady_hello_t h = { STEADY_MSG_TYPE, 1, role, (int32_t)getpid() };
    if (MsgSend(coid, &h, sizeof h, NULL, 0) != 0) {
        name_close(coid);
        return -1;
    }
    return coid;   /* kept open: when we die, the kernel tells the guard */
}

void steady_trace(int code, int a, int b)
{
#ifdef _NTO_TRACE_INSERTSUSEREVENT
    (void)TraceEvent(_NTO_TRACE_INSERTSUSEREVENT, _NTO_TRACE_USERFIRST + code, a, b);
#else
    (void)code; (void)a; (void)b;
#endif
}
