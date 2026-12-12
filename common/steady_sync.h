/*
 * steady_sync.h - lock-free helpers for shared memory between processes
 * of different priorities. Nothing here can block, so a low-priority
 * process can never hold up the control loop through shared memory.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_SYNC_H
#define STEADY_SYNC_H

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "steady_shm.h"

/* ---- sequence lock: one writer, any number of readers ---- */

static inline void steady_seq_write_begin(_Atomic uint32_t *seq)
{
    uint32_t s = atomic_load_explicit(seq, memory_order_relaxed);
    atomic_store_explicit(seq, s + 1u, memory_order_relaxed); /* odd: writing */
    atomic_thread_fence(memory_order_release);
}

static inline void steady_seq_write_end(_Atomic uint32_t *seq)
{
    uint32_t s = atomic_load_explicit(seq, memory_order_relaxed);
    atomic_store_explicit(seq, s + 1u, memory_order_release); /* even: stable */
}

/* Copy a seqlocked record. Returns 1 on a consistent copy, 0 if the writer
 * was active (the caller treats that as "no new data this cycle"; it never
 * spins, because a spinning high-priority reader could starve the writer). */
static inline int steady_seq_read(const void *src, void *dst, size_t n,
                                  _Atomic uint32_t *seq)
{
    uint32_t s1 = atomic_load_explicit(seq, memory_order_acquire);
    if (s1 & 1u)
        return 0;
    memcpy(dst, src, n);
    atomic_thread_fence(memory_order_acquire);
    uint32_t s2 = atomic_load_explicit(seq, memory_order_relaxed);
    return s1 == s2;
}

/* ---- event list: several writers, one atomic ticket each ---- */

static inline void steady_event_post(steady_events_t *ev, uint32_t source,
                                     uint32_t code, int32_t value, int32_t value2,
                                     int64_t t_ns, uint64_t k, const char *text)
{
    if (!ev)
        return;
    uint32_t t = atomic_fetch_add_explicit(&ev->ticket, 1u, memory_order_relaxed);
    steady_event_t *e = &ev->e[t % STEADY_EVENTS_RING];
    atomic_store_explicit(&e->seq, 0u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    e->source = source;
    e->code = code;
    e->value = value;
    e->value2 = value2;
    e->t_ns = t_ns;
    e->k = k;
    if (text) {
        size_t n = strnlen(text, sizeof e->text - 1);
        memcpy(e->text, text, n);
        e->text[n] = '\0';
    } else {
        e->text[0] = '\0';
    }
    atomic_store_explicit(&e->seq, t + 1u, memory_order_release);
}

/* Read event number t (0-based). Returns 1 if it is complete and still t. */
static inline int steady_event_get(const steady_events_t *ev, uint32_t t,
                                   steady_event_t *out)
{
    const steady_event_t *e = &ev->e[t % STEADY_EVENTS_RING];
    uint32_t s1 = atomic_load_explicit(&e->seq, memory_order_acquire);
    if (s1 != t + 1u)
        return 0;
    memcpy(out, e, sizeof *out);
    atomic_thread_fence(memory_order_acquire);
    return atomic_load_explicit(&e->seq, memory_order_relaxed) == s1;
}

#endif /* STEADY_SYNC_H */
