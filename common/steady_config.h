/*
 * steady_config.h - every timing, safety and scheduling constant in one place.
 *
 * Units are part of every name (_NS, _MS, _DEG, _HZ, _SAMPLES). The control
 * loop, the simulated drivers and the host simulator all include this file,
 * so a number changed here changes everywhere.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_CONFIG_H
#define STEADY_CONFIG_H

/* ---- Time base: the IMU sample clock is the only clock in the system ---- */
#define STEADY_RATE_HZ            500
#define STEADY_PERIOD_NS          2000000LL          /* 2 ms */
#define STEADY_DT_S               0.002
#define STEADY_AXES               2                  /* 0 = pitch, 1 = roll */

/* Decimation for the predictors (WFLC and AI run at 125 Hz). */
#define STEADY_DECIM              4
#define STEADY_DEC_RATE_HZ        (STEADY_RATE_HZ / STEADY_DECIM)

/* The simulated IMU reports angular rate one sample late, like the
 * group delay of a real MEMS gyro's internal filter. */
#define STEADY_SENSOR_DELAY_SAMPLES 1

/* ---- Control-loop budget ---- */
#define STEADY_CTL_BUDGET_NS      300000LL   /* steady-ctl's own work per cycle */
/* A cycle meets its deadline if the servo command is sent before the next
 * sample is stamped (one period after the sample it was computed from). */

/* ---- Safety limits ---- */
#define STEADY_SERVO_LIMIT_DEG    30.0f      /* mechanical range of the actuator */
#define STEADY_CMD_LIMIT_DEG      15.0f      /* steady-ctl never commands beyond this: the largest
                                                * tremor in the evaluation data peaks at 13.9 deg;
                                                * no result changes at 15 (docs/hazards.md, row 1) */
#define STEADY_CMD_RATE_DPS       600.0f     /* steady-ctl slew limit */
#define STEADY_SAFE_RATE_DPS      60.0f      /* ramp to level whenever cancelling stops */
#define STEADY_WATCHDOG_SAMPLES   25         /* 50 ms without a command => centre */
#define STEADY_MAX_GYRO_DPS       2000.0f    /* sensor full scale; beyond is a fault */

/* ---- AI predictor contract ---- */
#define STEADY_AI_WINDOW          48         /* decimated samples = 384 ms of history */
#define STEADY_AI_NH              8          /* horizons: 5, 10, ... 40 ms */
#define STEADY_AI_H0_MS           5.0f
#define STEADY_AI_HSTEP_MS        5.0f
#define STEADY_AI_MAX_AGE_SAMPLES 12         /* prediction older than 24 ms is stale */
#define STEADY_AI_MAX_PRED_DEG    20.0f      /* larger predicted tremor is "wild" */
#define STEADY_AI_FROZEN_UPDATES  8          /* identical outputs this many times => frozen */
#define STEADY_AI_DISAGREE        3.0        /* AI-WFLC disagreement, in units of the WFLC's own
                                                * power, that rules the AI out (a turned AI: 4) */
#define STEADY_AI_DISAGREE_HOLD   128        /* ...for at least this many cycles (256 ms): by then
                                                * the referee has scored it and keeps it out */

/* ---- Priorities (SCHED_FIFO unless noted) ----
 * QNX lets any process use priorities 1..63; 64 and above need the
 * PROCMGR_AID_PRIORITY ability, which steady-ai denies itself. So the whole
 * control chain sits ABOVE 63: even an AI that raises itself to 63 and spins
 * on every CPU cannot delay the sensor, the loop, the servo or the guard. */
#define STEADY_PRIO_UNPRIV_MAX    63         /* procnto default (-P) */
#define STEADY_PRIO_IMU           101
#define STEADY_PRIO_CTL           100
#define STEADY_PRIO_SERVO         99
#define STEADY_PRIO_GUARD         70
#define STEADY_PRIO_HOG           40         /* steady-hog's default: a runaway below the chain */
#define STEADY_PRIO_AI            20         /* SCHED_RR */
#define STEADY_PRIO_TAP           10         /* SCHED_RR */
#define STEADY_PRIO_CTL_DEMOTED   30         /* the priority demo: the loop below the hog */
#define STEADY_PRIO_CTL_MAX       STEADY_PRIO_CTL   /* operators may lower the loop, never raise it past this */

/* ---- Identities: the AI runs as its own unprivileged user ----
 * A dedicated uid and gid with no login and no entry in /etc/passwd, so no
 * person or other program shares the AI's identity (not the stock user1). */
#define STEADY_AI_UID             1101
#define STEADY_AI_GID             1101

/* ---- Names ---- */
#define STEADY_DEV_IMU            "/dev/imu0"
#define STEADY_DEV_SERVO          "/dev/servo0"
#define STEADY_SHM_IMU            "/steady_imu"      /* gyro samples: ctl, ai read */
#define STEADY_SHM_TRUTH          "/steady_truth"    /* simulation truth: servo-sim only */
#define STEADY_SHM_WORLD          "/steady_world"    /* spoon state from servo-sim */
#define STEADY_SHM_PRED           "/steady_pred"     /* AI prediction slot */
#define STEADY_SHM_LOG            "/steady_log"      /* per-cycle records from ctl */
#define STEADY_SHM_EVENTS         "/steady_events"   /* event list */
#define STEADY_SHM_CMD            "/steady_cmd"      /* operator settings */
#define STEADY_SHM_GUARD          "/steady_guard"    /* pids of the supervised processes */
#define STEADY_GUARD_NAME         "steady-guard"
#define STEADY_TELEMETRY_PORT     7400

#endif /* STEADY_CONFIG_H */
