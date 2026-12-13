/*
 * steady_shm.h - layouts of every shared-memory object, plus the enums that
 * travel between processes. Plain C11, no QNX calls, so the host simulator,
 * the host tests and the QNX processes share one definition.
 *
 * Rules for every structure here:
 *  - one writer per object (except the event list, which uses an atomic ticket);
 *  - readers never block a writer: rings use an atomic write index, single
 *    records use a sequence lock (seq odd while writing);
 *  - every float that crosses a process boundary is checked with isfinite()
 *    by the reader before use.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_SHM_H
#define STEADY_SHM_H

#include <stdint.h>
#include <stdatomic.h>
#include "steady_config.h"

#define STEADY_SHM_VERSION 2u   /* 2: due-time sensor stamps, guard-owned AI pid, whole-run score */
#define STEADY_MAGIC_IMU    0x53494D55u /* "SIMU" */
#define STEADY_MAGIC_TRUTH  0x53545254u
#define STEADY_MAGIC_WORLD  0x53574C44u
#define STEADY_MAGIC_PRED   0x53505244u
#define STEADY_MAGIC_LOG    0x534C4F47u
#define STEADY_MAGIC_EVENTS 0x53455654u
#define STEADY_MAGIC_CMD    0x53434D44u
#define STEADY_MAGIC_GUARD  0x53475244u

/* ------------------------------------------------------------------ */
/* Predictor sources and fallback reasons                              */
/* ------------------------------------------------------------------ */
enum steady_src {
    STEADY_SRC_NONE = 0,   /* no cancelling (warm-up or switched off) */
    STEADY_SRC_WFLC = 1,   /* weighted-frequency Fourier linear combiner */
    STEADY_SRC_AI = 2,     /* neural predictor */
    STEADY_SRC_NOPRED = 3, /* cancel the current estimate, no look-ahead (baseline) */
    STEADY_SRC_ORACLE = 4, /* perfect future, host simulator only */
    STEADY_SRC_SAFE = 5    /* fault: actuator centred */
};

enum steady_reason {
    STEADY_WHY_OK = 0,
    STEADY_WHY_WARMUP,      /* predictors still converging */
    STEADY_WHY_AI_ABSENT,   /* no AI process / no slot */
    STEADY_WHY_AI_STALE,    /* prediction too old (late or dead AI) */
    STEADY_WHY_AI_NAN,      /* not a number */
    STEADY_WHY_AI_RANGE,    /* out of range (wild) */
    STEADY_WHY_AI_FROZEN,   /* output stopped changing */
    STEADY_WHY_AI_WARMUP,   /* AI error not yet measured */
    STEADY_WHY_AI_WORSE,    /* AI recent error above WFLC's */
    STEADY_WHY_FORCED,      /* operator forced a predictor */
    STEADY_WHY_CANCEL_OFF,  /* operator switched cancelling off */
    STEADY_WHY_INTERNAL,    /* NaN inside the loop: safe state */
    STEADY_WHY_NO_TREMOR,   /* do-no-harm gate: acting would not beat doing nothing */
    STEADY_WHY_AI_DISAGREES /* AI far from a WFLC with a good record, this cycle */
};

enum steady_mode {          /* operator choice of predictor */
    STEADY_MODE_AUTO = 0,   /* AI when trusted, else WFLC */
    STEADY_MODE_NONE = 1,   /* no cancelling: an ordinary spoon */
    STEADY_MODE_WFLC = 2,
    STEADY_MODE_AI = 3,     /* AI only if valid, else WFLC (still guarded) */
    STEADY_MODE_NOPRED = 4,
    STEADY_MODE_ORACLE = 5  /* host simulator only */
};

enum steady_ai_fault {      /* fault injection in steady-ai, for the demo */
    STEADY_AI_FAULT_NONE = 0,
    STEADY_AI_FAULT_WILD = 1,
    STEADY_AI_FAULT_FROZEN = 2,
    STEADY_AI_FAULT_LATE = 3,
    STEADY_AI_FAULT_NAN = 4,
    STEADY_AI_FAULT_HOG = 5,
    STEADY_AI_FAULT_INVERT = 6   /* in range, fresh, plausible, and the wrong way */
};

enum steady_event_code {
    STEADY_EV_START = 1,
    STEADY_EV_SRC_SWITCH,     /* value = new src, value2 = reason */
    STEADY_EV_PROC_DIED,      /* value = role */
    STEADY_EV_PROC_RESTART,   /* value = role, value2 = pid */
    STEADY_EV_WATCHDOG_SAFE,  /* actuator centred by servo-sim */
    STEADY_EV_WATCHDOG_CLEAR,
    STEADY_EV_CMD_LATE,       /* a servo command missed its frame */
    STEADY_EV_DEADLINE_MISS,
    STEADY_EV_SETTING,        /* operator changed a setting */
    STEADY_EV_FAULT_SAVED     /* steady-tap wrote a fault capture */
};

enum steady_role { STEADY_ROLE_CTL = 1, STEADY_ROLE_AI = 2, STEADY_ROLE_GUARD = 3,
                   STEADY_ROLE_SERVO = 4, STEADY_ROLE_IMU = 5, STEADY_ROLE_TAP = 6 };

/* ------------------------------------------------------------------ */
/* /steady_imu: what the sensor reports (gyro only)                    */
/* ------------------------------------------------------------------ */
#define STEADY_IMU_RING 1024u   /* 2.048 s of history, power of two */

typedef struct {
    uint64_t k;               /* sample index */
    int64_t t_ns;             /* CLOCK_MONOTONIC instant the sample was DUE: its slot
                               * on the 2 ms timer grid, as a real sensor's data-ready
                               * line would fire. Every delay downstream, including
                               * imu-sim's own lateness, is measured from here. */
    float gyro_dps[STEADY_AXES];
    uint32_t clip_id;
    uint32_t flags;
    uint32_t late_ns;         /* how late imu-sim itself ran for this sample */
    uint32_t reserved;
} steady_imu_sample_t;

typedef struct {
    uint32_t magic, version;
    _Atomic uint64_t write_index;   /* number of samples written so far */
    steady_imu_sample_t s[STEADY_IMU_RING];
} steady_imu_ring_t;

/* ------------------------------------------------------------------ */
/* /steady_truth: the simulated world. The controller never maps this.  */
/* ------------------------------------------------------------------ */
typedef struct {
    uint64_t k;
    float hand_deg[STEADY_AXES];     /* true handle angle (voluntary + tremor) */
    float tremor_deg[STEADY_AXES];   /* true tremor component, for scoring */
} steady_truth_sample_t;

typedef struct {
    uint32_t magic, version;
    _Atomic uint64_t write_index;
    char clip_label[32];
    steady_truth_sample_t s[STEADY_IMU_RING];
} steady_truth_ring_t;

/* ------------------------------------------------------------------ */
/* /steady_world: spoon state, written by servo-sim (seqlock)           */
/* ------------------------------------------------------------------ */
typedef struct {
    _Atomic uint32_t seq;
    uint32_t magic, version;
    uint64_t k;                       /* world step index */
    float hand_deg[STEADY_AXES];
    float act_deg[STEADY_AXES];
    float bowl_deg[STEADY_AXES];      /* steady spoon = hand + actuator */
    float plain_rel_deg[STEADY_AXES]; /* ordinary spoon tilt vs intended */
    float steady_rel_deg[STEADY_AXES];
    float reduction;                  /* 1 - rms(residual)/rms(tremor), last ~4 s */
    float rms_tremor_deg, rms_residual_deg;
    uint32_t spills_plain, spills_steady;
    float minutes;                    /* time since the counters were reset */
    uint32_t profile;                 /* 0 hobby, 1 digital */
    uint32_t frame_samples;           /* actuator latches when k % frame == 0 */
    float tau_ms;                     /* actuator first-order lag */
    uint32_t safe_state;              /* 1 while the watchdog holds it centred */
    uint32_t watchdog_trips;
    uint32_t late_cmds;               /* commands that arrived after their frame */
    uint64_t cmds;
    uint64_t last_cmd_k;
    char clip_label[32];
    float reduction_total;            /* the same, over everything since the counters were reset */
    uint32_t reserved;
} steady_world_t;

/* ------------------------------------------------------------------ */
/* /steady_pred: the AI's only output (seqlock). Treated as untrusted. */
/* ------------------------------------------------------------------ */
typedef struct {
    _Atomic uint32_t seq;
    uint32_t magic, version;
    uint64_t base_k;          /* sample index the prediction is relative to */
    int64_t base_t_ns;
    int64_t written_t_ns;
    uint32_t model_id;
    uint32_t n_h;
    float h_ms[STEADY_AI_NH];
    float pred_deg[STEADY_AXES][STEADY_AI_NH];
    uint32_t pid;             /* the writer's pid: the loop uses the slot only while
                               * this matches the AI pid steady-guard publishes */
    uint32_t updates;
    uint32_t fault;           /* echo of the injected fault, for the dashboard */
    uint32_t infer_ns;        /* last inference time */
    uint32_t infer_max_ns;
    uint32_t reserved;
} steady_pred_slot_t;

/* ------------------------------------------------------------------ */
/* /steady_log: one record per control cycle, written by steady-ctl    */
/* ------------------------------------------------------------------ */
#define STEADY_LOG_RING 4096u  /* 8.2 s */

typedef struct {
    uint64_t k;
    int64_t t_sample_ns;
    uint32_t wake_ns;       /* sample stamp -> steady-ctl running */
    uint32_t compute_ns;    /* steady-ctl's own work */
    uint32_t total_ns;      /* sample stamp -> servo command sent */
    uint8_t src, reason, deadline_met, prio;
    float cmd_deg[STEADY_AXES];
    float pred_deg[STEADY_AXES];
    float horizon_ms;
    float wflc_hz;
    float err_ai, err_wflc;  /* recent mean-square prediction error, deg^2 */
    uint32_t ai_age_samples;
    uint32_t extra_delay_samples;
} steady_cycle_t;

typedef struct {
    uint32_t magic, version;
    uint32_t ctl_pid, reserved;     /* pid of the steady-ctl now running */
    _Atomic uint64_t write_index;
    _Atomic uint64_t misses;
    _Atomic uint64_t cycles;
    steady_cycle_t r[STEADY_LOG_RING];
} steady_log_ring_t;

/* ------------------------------------------------------------------ */
/* /steady_events: short event list, several writers                   */
/* ------------------------------------------------------------------ */
#define STEADY_EVENTS_RING 256u

typedef struct {
    _Atomic uint32_t seq;     /* ticket + 1 once complete; 0 while writing */
    uint32_t source;          /* enum steady_role */
    uint32_t code;            /* enum steady_event_code */
    int32_t value, value2;
    int64_t t_ns;
    uint64_t k;
    char text[48];
} steady_event_t;

typedef struct {
    uint32_t magic, version;
    _Atomic uint32_t ticket;
    steady_event_t e[STEADY_EVENTS_RING];
} steady_events_t;

/* ------------------------------------------------------------------ */
/* /steady_guard: written only by steady-guard (root, 0644)            */
/* The authority on "which pid is the AI": never the AI's own slot,    */
/* which the AI could fill with any pid it liked. pid[1] drops to 0    */
/* the moment the AI dies, and the loop stops using the slot at once:  */
/* the guard never writes the AI's slot (two writers would break its   */
/* seqlock).                                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t magic, version;
    _Atomic uint32_t pid[2];         /* [0] steady-ctl, [1] steady-ai; 0 = not running */
    _Atomic uint32_t restarts[2];
} steady_guard_info_t;

/* ------------------------------------------------------------------ */
/* /steady_cmd: operator settings, written only by root via steady-cmd */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t magic, version;
    _Atomic uint32_t gen;            /* bumped on every change */
    _Atomic uint32_t profile;        /* 0 hobby, 1 digital */
    _Atomic uint32_t clip;           /* index into the clip list */
    _Atomic uint32_t extra_delay_ms; /* uncompensated delay injected in steady-ctl */
    _Atomic uint32_t mode;           /* enum steady_mode */
    _Atomic uint32_t ai_fault;       /* enum steady_ai_fault */
    _Atomic uint32_t ctl_prio;       /* steady-ctl applies this to itself */
    _Atomic uint32_t reset_counters; /* bump to reset spill counters */
    _Atomic uint32_t record;         /* 1 = steady-tap records every cycle to CSV */
    char record_name[32];
} steady_cmd_t;

#endif /* STEADY_SHM_H */
