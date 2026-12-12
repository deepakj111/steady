/*
 * soup.c - see soup.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "soup.h"
#include <string.h>

void steady_soup_init(steady_soup_t *s)
{
    memset(s, 0, sizeof *s);
    s->armed = 1;
}

int steady_soup_step(steady_soup_t *s, const float rel_deg[STEADY_AXES])
{
    double m2 = 0.0;
    for (int a = 0; a < STEADY_AXES; a++) {
        s->rel[a] = isfinite(rel_deg[a]) ? rel_deg[a] : 90.0f;
        m2 += (double)s->rel[a] * s->rel[a];
    }
    s->mag = (float)sqrt(m2);

    int spilled = 0;
    if (s->mag > STEADY_SOUP_MARGIN_DEG) {
        s->below = 0;
        if (++s->above >= STEADY_SOUP_PERSIST && s->armed) {
            s->spills++;
            s->armed = 0;
            s->pour = 0;
            spilled = 1;
        } else if (!s->armed && ++s->pour >= STEADY_SOUP_POUR) {
            s->spills++;          /* still tilted: still pouring */
            s->pour = 0;
            spilled = 1;
        }
    } else {
        /* a brief dip back inside the margin does not stop the pouring: only
         * a real return (REARM samples inside) does. Otherwise a bowl swinging
         * fast past the rim would count as one spill however long it swung. */
        s->above = 0;
        if (++s->below >= STEADY_SOUP_REARM) {
            s->armed = 1;
            s->pour = 0;
        }
    }
    return spilled;
}
