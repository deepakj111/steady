/*
 * soup.h - when does a full spoon spill?
 *
 * The person keeps the spoon roughly level on purpose; tremor tilts it
 * around that intended orientation. Soup spills when the tilt away from
 * the intended orientation exceeds the spoon's free-board angle. The clip
 * separates intended motion from tremor, so the world passes the exact
 * tilt away from intent: the tremor for the ordinary spoon, the tremor
 * plus the actuator angle for Steady.
 *
 * Free-board from geometry, fixed once and never tuned to a result:
 *   bowl half-length 25 mm, soup 2.5 mm below the rim
 *   margin = atan(2.5 / 25) = 5.7 degrees.
 * A spill is counted when the tilt stays beyond the margin for 20 ms; the
 * counter re-arms after the tilt has been back inside the margin for 20 ms.
 * Until then, every further 100 ms spent beyond the margin is one more
 * spill (brief dips inside do not reset that), so a bowl that keeps
 * swinging past the rim keeps counting.
 *
 * Not modelled, and likely to matter on real hardware: sloshing, and the
 * hand's translational acceleration, which tilts the soup's surface by
 * atan(a/g) without any tilt of the bowl (1 mm of tremor at 5 Hz is about
 * 1 m/s^2, i.e. 5.7 degrees on its own). A gimbal that levels the bowl does
 * not remove that. So the soup test is an angular measure: it compares
 * tilt at the bowl, not the full physics of a spill.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_SOUP_H
#define STEADY_SOUP_H

#include <stdint.h>
#include "filters.h"
#include "../common/steady_config.h"

#define STEADY_SOUP_MARGIN_DEG     5.7f
#define STEADY_SOUP_PERSIST        10     /* samples beyond margin (20 ms) */
#define STEADY_SOUP_REARM          10     /* samples back inside (20 ms) */
#define STEADY_SOUP_POUR           50     /* continuous exceedance per extra spill */

typedef struct {
    float rel[STEADY_AXES];   /* tilt away from intended orientation */
    float mag;
    int above, below, armed, pour;
    uint32_t spills;
} steady_soup_t;

void steady_soup_init(steady_soup_t *s);
/* rel_deg: tilt away from the intended orientation. Returns 1 on a spill. */
int steady_soup_step(steady_soup_t *s, const float rel_deg[STEADY_AXES]);

#endif
