/* What the payload and the renderer inside SceShellUI send each other over
 * loopback UDP. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>

/* raise it when anything here or in the renderer changes: the renderer stays in
 * the system UI until the PS5 restarts, so a newer payload can meet an older one */
#define VU_PROTOCOL 7
#define VU_PORT_SCREEN 47961 /* payload -> renderer */
#define VU_PORT_PAD 47962    /* renderer -> payload */
#define VU_MAGIC_SCREEN 0x32435556u
#define VU_MAGIC_PAD 0x50435556u

/* sizes and places in 4K pixels (3840 wide); the look is FloridaPerf's */
#define VU_MENU_ROWS 6
#define VU_MENU_TEXTS (2 + 2 * VU_MENU_ROWS + 3)
#define VU_STATS_TEXTS 20
#define VU_BARS 48
#define VU_BAR_MAX 250 /* a bar's full height: 50 ms */

struct vu_text {
    int16_t x, y;  /* in its card; y is the middle of the line */
    uint8_t size;
    uint8_t bold;
    uint8_t right; /* x is where the text ends */
    uint8_t rgb[3];
    char s[54];
};

struct vu_screen {
    uint32_t magic;
    uint8_t menu, stats; /* which cards are on screen */
    uint8_t row;         /* the highlighted one */
    uint8_t reserved;
    struct vu_text menu_text[VU_MENU_TEXTS];
    struct vu_text stats_text[VU_STATS_TEXTS];
    uint8_t bar[VU_BARS]; /* frame times, oldest first */
};

struct vu_pad {
    uint32_t magic;
    uint32_t buttons;
};
