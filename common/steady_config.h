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
#define STEADY_CMD_LIMIT_DEG      25.0f      /* steady-ctl never commands beyond this */
#define STEADY_CMD_RATE_DPS       600.0f     /* steady-ctl slew limit */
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

/* ---- Priorities (SCHED_FIFO unless noted) ---- */
#define STEADY_PRIO_IMU           61
#define STEADY_PRIO_CTL           60
#define STEADY_PRIO_SERVO         59
#define STEADY_PRIO_GUARD         50
#define STEADY_PRIO_AI            20         /* SCHED_RR */
#define STEADY_PRIO_TAP           10         /* SCHED_RR */

/* ---- Identities: the AI runs as its own unprivileged user ---- */
#define STEADY_AI_UID             1001
#define STEADY_AI_GID             1001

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
