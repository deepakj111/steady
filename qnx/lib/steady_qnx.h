/*
 * steady_qnx.h - QNX 8.0 helpers shared by Steady's processes:
 * scheduling, memory locking, cycle-accurate time, shared memory,
 * kernel trace events, the supervisor handshake and the devctl contract.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_QNX_H
#define STEADY_QNX_H

#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <devctl.h>
#include <sys/siginfo.h>
#include "../../common/steady_config.h"

/* ---- devctl contract of /dev/imu0 and /dev/servo0 ---- */
typedef struct {
    struct sigevent ev;       /* registered with MsgRegisterEvent() by the client */
    uint32_t decimation;      /* deliver when k % decimation == decimation - 1 */
    uint32_t reserved;
} steady_imu_subscribe_t;

typedef struct {
    uint64_t k;               /* sample the command was computed from */
    float cmd_deg[STEADY_AXES];
    uint32_t src;
    uint32_t reserved;
} steady_servo_cmd_t;

#define DCMD_STEADY_IMU_SUBSCRIBE __DIOT(_DCMD_MISC, 0x51, steady_imu_subscribe_t)
#define DCMD_STEADY_SERVO_CMD     __DIOT(_DCMD_MISC, 0x52, steady_servo_cmd_t)

/* ---- pulse codes (private channels) ---- */
#define STEADY_PULSE_SAMPLE  (_PULSE_CODE_MINAVAIL + 1)
#define STEADY_PULSE_TIMER   (_PULSE_CODE_MINAVAIL + 2)

/* ---- supervisor handshake: client -> steady-guard ---- */
#define STEADY_MSG_TYPE 0x5300u   /* outside _IO_BASE.._IO_MAX */
typedef struct {
    uint16_t type;            /* STEADY_MSG_TYPE */
    uint16_t subtype;         /* 1 = hello */
    int32_t role;             /* enum steady_role */
    int32_t pid;
} steady_hello_t;

/* ---- helpers ---- */
int steady_set_prio(int prio, int policy);        /* calling thread; returns errno */
int steady_lock_memory(size_t stack_bytes);        /* mlockall + touch the stack */
int64_t steady_now_ns(void);                       /* CLOCK_MONOTONIC */
uint64_t steady_cycles(void);                      /* ClockCycles() */
uint64_t steady_cycles_to_ns(uint64_t cycles);
uint32_t steady_tick_ns(void);                     /* ClockPeriod() */

/* Create (or reuse) a shared-memory object whose size only its creator may
 * change (shm_ctl SHMCTL_SEAL), owned by root:gid with the given mode.
 * Used for the AI's slot: the AI may write it but can never shrink it under
 * the loop's feet. An existing object is reused only if root owns it and it
 * has the right size; anything else is unlinked and made again. */
void *steady_shm_create_sealed(const char *name, size_t size, gid_t gid, mode_t mode);
/* Map a shared-memory object that root owns. create: make it (O_EXCL) or
 * reuse root's; an object anyone else made is removed, never used.
 * Without create, an object not owned by root is refused (EPERM).
 * Returns NULL on failure (errno set). */
void *steady_shm_map(const char *name, size_t size, int create, int writable, mode_t mode);
/* Same, but retries for up to timeout_ms (start-up only, never in a loop). */
void *steady_shm_wait(const char *name, size_t size, int writable, int timeout_ms);
int steady_open_wait(const char *path, int flags, int timeout_ms);

/* The CPU the control loop runs on (the last one), and pinning the calling
 * thread to a CPU (returns errno). A real-time loop owns a core: the priority
 * demo then puts a runaway thread on that same core. */
int steady_loop_cpu(void);
int steady_pin_to_cpu(int cpu);
/* Keep the calling thread off this CPU (the loop's) by pinning it to one of
 * the others, chosen by slot, so the helpers spread out: on four CPUs the AI
 * gets CPU 0, the supervisor 1 and telemetry 2. (QNX 8.0 refuses a runmask of
 * "all but one" unless the image defines that cluster.) Returns errno. */
#define STEADY_CPU_SLOT_AI    0
#define STEADY_CPU_SLOT_GUARD 1
#define STEADY_CPU_SLOT_TAP   2
int steady_keep_off_cpu(int cpu, int slot);

/* Connect to steady-guard and say hello; returns the coid or -1. */
int steady_guard_hello(int role);

/* Kernel trace user events (cheap no-ops unless tracelogger runs). */
void steady_trace(int code, int a, int b);
#define STEADY_TRACE_CYCLE_START 1
#define STEADY_TRACE_CYCLE_END   2
#define STEADY_TRACE_SRC_SWITCH  3
#define STEADY_TRACE_AI_INFER    4

#endif
