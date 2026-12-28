/* menu.c - what the menu and the stats card say; the renderer only draws them.
 * Sizes, places and colours are FloridaPerf's (menu_draw.h), in 4K pixels.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "vu.h"

enum { ROW_FPS, ROW_RES, ROW_TRIGGERS, ROW_STATS, ROW_SAVE, ROW_SAFE, ROW_COUNT };
_Static_assert(ROW_COUNT == VU_MENU_ROWS, "the card has room for these rows");
#define COMBO (BTN_R1 | BTN_TOUCH)

#define CYAN 0x4adaf5u
#define VAL 0xe8ecf2u
#define MUTED 0xa4aebeu
#define GREEN 0x56ec62u
#define AMBER 0xf8a838u
#define ORANGE 0xf89838u
#define PURPLE 0xd074f6u
#define GOLD 0xf6ce3eu
#define WARM 0xffc460u
#define HOT 0xff5c6eu

static const char *const SAFE_LABEL[SAFE_COUNT] = {"Off", "60 FPS only", "No patches"};
static const char *const SAVE_LABEL[] = {
    [SAVE_NONE] = "Press Cross", [SAVE_ASKED] = "Saving", [SAVE_WAIT] = "Saving",
    [SAVE_BUSY] = "Saving",      [SAVE_DONE] = "Saved",   [SAVE_FAILED] = "Failed",
    [SAVE_MISSION] = "Not in missions", [SAVE_REFUSED] = "Not right now"};
static const int FPS_VALUES[] = {60, 120, 0};
#define FPS_COUNT 3

static void change(int row, int step, struct settings *s) {
    int i = 0;
    if (row == ROW_FPS) {
        while (i < FPS_COUNT - 1 && FPS_VALUES[i] != s->fps)
            i++;
        s->fps = FPS_VALUES[(i + step + FPS_COUNT) % FPS_COUNT];
    } else if (row == ROW_RES) {
        s->res = (s->res + step + RES_COUNT) % RES_COUNT;
    } else if (row == ROW_TRIGGERS) {
        s->triggers = !s->triggers;
    } else if (row == ROW_STATS) {
        s->stats = !s->stats;
    } else {
        s->safe = (s->safe + step + SAFE_COUNT) % SAFE_COUNT;
    }
}

int menu_input(struct menu *m, uint32_t b, struct settings *s) {
    const uint32_t hit = b & ~m->prev;
    /* L1 too means another tool's shortcut */
    const int combo = (b & COMBO) == COMBO && !(b & BTN_L1) && (hit & COMBO);
    int step;
    m->prev = b;
    if (!b)
        m->releasing = 0;
    if (!m->open) {
        if (combo && !m->releasing) {
            m->open = 1;
            m->row = 0;
        }
        return 0;
    }
    if (combo || (hit & BTN_CIRCLE)) {
        m->open = 0;
        m->releasing = 1;
        return 0;
    }
    if (hit & BTN_UP)
        m->row = (m->row + ROW_COUNT - 1) % ROW_COUNT;
    if (hit & BTN_DOWN)
        m->row = (m->row + 1) % ROW_COUNT;
    if (m->row == ROW_SAVE) { /* a button, not a setting */
        m->save |= (hit & BTN_CROSS) != 0;
        return 0;
    }
    step = hit & (BTN_RIGHT | BTN_CROSS) ? 1 : hit & BTN_LEFT ? -1 : 0;
    if (step)
        change(m->row, step, s);
    return step != 0;
}

int menu_blocks_game(const struct menu *m) {
    return m->open || m->releasing;
}

__attribute__((format(printf, 6, 7)))
static void text(struct vu_text *t, int x, int y, int size, uint32_t rgb, const char *fmt, ...) {
    va_list ap;
    t->x = (int16_t)x;
    t->y = (int16_t)y;
    t->size = (uint8_t)size;
    t->bold = 1;
    t->rgb[0] = (uint8_t)(rgb >> 16);
    t->rgb[1] = (uint8_t)(rgb >> 8);
    t->rgb[2] = (uint8_t)rgb;
    va_start(ap, fmt);
    vsnprintf(t->s, sizeof(t->s), fmt, ap);
    va_end(ap);
}

static void capitals(char *s) {
    for (; *s; s++)
        *s = (char)toupper((unsigned char)*s);
}

/* ------------------------------------------------------------- the menu */

#define MENU_L 24
#define MENU_R 680
#define HELP_Y (89 + 50 * ROW_COUNT)

static void row(struct vu_text *t, int i, int sel, const char *name, const char *value) {
    const int y = 79 + 50 * i, on = strcmp(value, "Off") && strcmp(value, "Game default");
    text(&t[0], MENU_L, y, 30, sel ? VAL : MUTED, "%s", name);
    text(&t[1], MENU_R, y, 30, on ? CYAN : sel ? VAL : MUTED, "%s", value);
    t[1].right = 1;
    capitals(t[0].s);
    capitals(t[1].s);
}

static void draw_menu(const struct menu *m, const struct settings *s,
                      const struct status *st, struct vu_text *t) {
    struct vu_text *help = t + 2 + 2 * ROW_COUNT;
    const char *h, *nl;
    int i;

    text(&t[0], MENU_L, 25, 26, CYAN, "VALENTINEUNLOCK");
    if (st->fps)
        text(&t[1], MENU_R, 25, 26, MUTED, "%d FPS", st->fps);
    t[1].right = 1;
    row(t + 2, ROW_FPS, m->row == ROW_FPS, "Frame rate",
        s->fps == 120 ? "120 Hz" : s->fps ? "60 FPS" : "Game default");
    row(t + 4, ROW_RES, m->row == ROW_RES, "Resolution", RES_MODES[s->res].label);
    row(t + 6, ROW_TRIGGERS, m->row == ROW_TRIGGERS, "Triggers", s->triggers ? "On" : "Off");
    row(t + 8, ROW_STATS, m->row == ROW_STATS, "Stats", s->stats ? "On" : "Off");
    row(t + 10, ROW_SAVE, m->row == ROW_SAVE, "Quicksave", SAVE_LABEL[st->save]);
    row(t + 12, ROW_SAFE, m->row == ROW_SAFE, "Safe mode", SAFE_LABEL[s->safe]);

    if (m->row == ROW_RES)
        h = RES_MODES[s->res].help;
    else if (m->row == ROW_TRIGGERS)
        h = "L2 and R2 feel like the weapon in your hand,\non a DualSense. Changes right away.";
    else if (m->row == ROW_SAVE)
        h = "Saves where you are now, in the autosave\nslot. Not during missions.";
    else if (m->row == ROW_STATS)
        h = "FPS, frame times, temperatures and power\nat the top left of the screen.";
    else if (m->row == ROW_SAFE)
        h = "Turns itself on when RDR2 closes while\nstarting.";
    else if (s->fps == 120)
        h = "120 Hz output without the 60 FPS cap. Not\na locked 120: best with 1080p and VRR.";
    else if (s->fps)
        h = "Steady 60 on 60 Hz and 120 Hz screens,\nwith or without HDR.";
    else
        h = "The game's own 30 FPS.";
    for (i = 0; h && i < 2; i++, h = nl ? nl + 1 : NULL) {
        nl = strchr(h, '\n');
        text(&help[i], MENU_L, HELP_Y + 34 * i, 27, MUTED, "%.*s",
             nl ? (int)(nl - h) : (int)strlen(h), h);
        help[i].bold = 0;
    }
    if (st->launched && (s->fps != st->active.fps || s->res != st->active.res ||
                         s->safe != st->active.safe)) {
        text(&help[2], MENU_L, HELP_Y + 68, 27, WARM, "Saved. Restart RDR2 to use it.");
        help[2].bold = 0;
    }
}

/* ------------------------------------------------------- the stats card */

#define L 22   /* left column */
#define R 566
#define C2 292 /* second column */

/* "54%", or "--" when it isn't known */
static void number(struct vu_text *t, int x, int y, uint32_t rgb, int v, const char *unit) {
    if (v < 0)
        text(t, x, y, 26, MUTED, "--");
    else
        text(t, x, y, 26, rgb, "%d%s", v, unit);
}

static uint32_t level(int v, int warm, int hot) {
    return v >= hot ? HOT : v >= warm ? WARM : VAL;
}

static void draw_stats(const struct status *st, const struct stats *v, struct vu_text *t) {
    text(t++, L, 25, 26, CYAN, "RDR2");
    if (v->clock < 0)
        text(t++, 106, 25, 26, VAL, "PS5 HB");
    else /* the time in the game */
        text(t++, 106, 25, 26, VAL, "%02d:%02d", v->clock / 60, v->clock % 60);
    if (st->h) /* checkerboard renders half the width */
        text(t, R, 25, 26, MUTED, "%uP%s", st->h, st->w * 9 < st->h * 16 ? " CB" : "");
    t++->right = 1;

    text(t++, L, 67, 26, GREEN, "FPS");
    number(t++, 86, 67, GREEN, v->fps, "");
    text(t++, 188, 67, 26, AMBER, "1%%L");
    number(t++, 252, 67, AMBER, v->low1, "");
    text(t++, 372, 67, 26, MUTED, "FT");
    if (v->ft_x10 < 0)
        number(t++, 414, 67, VAL, -1, "");
    else
        text(t++, 414, 67, 26, VAL, "%d.%dMS", v->ft_x10 / 10, v->ft_x10 % 10);

    text(t++, L, 101, 26, CYAN, "CPU");
    number(t++, 86, 101, VAL, v->cpu_pct, "%");
    number(t++, 164, 101, level(v->cpu_c, 70, 85), v->cpu_c, "\u00b0C");
    text(t++, C2, 101, 26, ORANGE, "GPU");
    if (v->gpu_mhz < 0)
        number(t++, 358, 101, VAL, -1, "");
    else
        text(t++, 358, 101, 26, VAL, "%d.%02dGHZ", v->gpu_mhz / 1000, v->gpu_mhz % 1000 / 10);
    number(t, R, 101, level(v->gpu_c, 70, 85), v->gpu_c, "\u00b0C");
    t++->right = 1;

    text(t++, L, 135, 26, PURPLE, "VRAM");
    if (v->mem_mb < 0)
        number(t++, 108, 135, VAL, -1, "");
    else
        text(t++, 108, 135, 26, VAL, "%d.%d/16G", v->mem_mb / 1024, v->mem_mb % 1024 * 10 / 1024);
    text(t++, C2, 135, 26, GOLD, "SOC");
    number(t++, 358, 135, VAL, v->power_w, "W");
    if (v->fan_pct >= 0)
        text(t, R, 135, 26, level(v->fan_pct, 70, 90), "FAN %d%%", v->fan_pct);
    t->right = 1;
}

void menu_render(const struct menu *m, const struct settings *s, const struct status *st,
                 const struct stats *stats, struct vu_screen *o) {
    memset(o, 0, sizeof(*o));
    o->magic = VU_MAGIC_SCREEN;
    o->menu = m->open != 0;
    o->row = (uint8_t)m->row;
    if (m->open)
        draw_menu(m, s, st, o->menu_text);
    if (stats) {
        o->stats = 1;
        draw_stats(st, stats, o->stats_text);
        memcpy(o->bar, stats->bar, sizeof(o->bar));
    }
}
