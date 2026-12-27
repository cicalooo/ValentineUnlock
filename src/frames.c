/* frames.c - what the stats card says about frame times.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "vu.h"

#define BAR_US 125000u /* the graph is 6 s wide */
#define LOW_MAX (FRAMES / 100)

static uint32_t tenths(uint64_t us) {
    return us > 6000000 ? 60000 : (uint32_t)((us + 50) / 100);
}

/* moves the graph on; `worst` belongs to the bar that ends */
static void bars(struct frames *f, uint64_t now) {
    if (!f->bar_at || now - f->bar_at > VU_BARS * (uint64_t)BAR_US)
        f->bar_at = now - BAR_US;
    while (now - f->bar_at >= BAR_US) {
        /* no frame in it: the one still on screen */
        uint32_t v = f->bar_worst ? f->bar_worst : tenths(now - f->last);
        v = v / 2 > VU_BAR_MAX ? VU_BAR_MAX : v / 2;
        memmove(f->bar, f->bar + 1, VU_BARS - 1);
        f->bar[VU_BARS - 1] = (uint8_t)v;
        f->bar_worst = 0;
        f->bar_at += BAR_US;
    }
}

void frames_add(struct frames *f, uint64_t now, uint32_t count) {
    uint32_t i, ft;
    if (f->last && count) {
        ft = tenths((now - f->last) / count);
        for (i = 0; i < count && i < FRAMES; i++)
            f->ft[f->n++ % FRAMES] = (uint16_t)ft;
        if (ft > f->bar_worst)
            f->bar_worst = ft;
    }
    f->last = now;
}

void frames_view(struct frames *f, uint64_t now, struct stats *out) {
    uint32_t slow[LOW_MAX] = {0}, n = f->n < FRAMES ? f->n : FRAMES, i, k, ft, sum, frames;
    uint32_t want;

    out->fps = out->low1 = out->ft_x10 = -1;
    if (!f->last || !n) {
        memset(out->bar, 0, sizeof(out->bar));
        return;
    }
    bars(f, now);
    memcpy(out->bar, f->bar, sizeof(out->bar));

    /* the last second; a frame that is stuck on screen counts too */
    sum = now - f->last > 100000 ? tenths(now - f->last) : 0;
    for (i = 0, frames = 0; i < n && sum < 10000; i++, frames++)
        sum += f->ft[(f->n - 1 - i) % FRAMES];
    out->fps = sum ? (int)((frames * 10000 + sum / 2) / sum) : -1;
    out->ft_x10 = frames ? (int)((sum + frames / 2) / frames) : -1;

    /* the slowest hundredth of the last 10 s, slowest first */
    want = 0;
    for (i = 0, sum = 0; i < n && sum < 100000; i++) {
        ft = f->ft[(f->n - 1 - i) % FRAMES];
        sum += ft;
        for (k = LOW_MAX; k && slow[k - 1] < ft; k--)
            if (k < LOW_MAX)
                slow[k] = slow[k - 1];
        if (k < LOW_MAX)
            slow[k] = ft;
        want = i + 1;
    }
    if (want < 100)
        return; /* too few to say */
    want /= 100;
    for (k = 0, sum = 0; k < want; k++)
        sum += slow[k];
    out->low1 = sum ? (int)((want * 10000 + sum / 2) / sum) : -1;
}
