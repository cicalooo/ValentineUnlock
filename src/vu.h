/* ValentineUnlock - shared types. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "menu_wire.h"

#define VU_VERSION "0.3.0"
#define VU_DIR "/data/ValentineUnlock"

/* ---- game memory (mem.c on the console, tests/ on the PC) ---- */
int proc_read(uint32_t pid, uint64_t addr, void *out, uint32_t len);
int proc_write(uint32_t pid, uint64_t addr, const void *data, uint32_t len);
int proc_base(uint32_t pid, uint64_t *base);
uint64_t proc_sym(uint32_t pid, const char *lib, const char *name);
void sleep_ms(unsigned ms);
void logmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* ---- settings and the launch guard (config.c) ---- */
enum { RES_4K_CB, RES_1080P, RES_DEFAULT, RES_COUNT };

struct res_mode {
    const char *key, *label, *help;
    uint32_t w, h; /* frame size; 0 = leave the game alone */
    uint8_t cb;    /* checkerboard: half the width is rendered */
};
extern const struct res_mode RES_MODES[RES_COUNT];

/* how much is patched at launch; one step down after each failed launch.
 * SAFE_FPS_ONLY is the 60fps patch alone, whatever the frame rate setting */
enum { SAFE_OFF, SAFE_FPS_ONLY, SAFE_NOTHING, SAFE_COUNT };

struct settings {
    int fps; /* 60, 120 (the 120 Hz mode) or 0: the game's own 30 */
    int res;
    int stats;         /* the stats card */
    int safe;          /* SAFE_* */
    int pending;       /* a patched launch hasn't proved itself yet */
    int menu_any_game; /* menu test without RDR2 */
    int hz_pending;    /* the 120 Hz permission is being given right now */
    int extras_pending; /* script.c's code hasn't proved itself in this launch yet */
    int triggers;      /* adaptive triggers */
};
void settings_default(struct settings *s);
int settings_load(struct settings *s, const char *path);
int settings_save(const struct settings *s, const char *path);
/* the patched launch ended before it proved itself; 1 if the level changed */
int guard_failed(struct settings *s);
/* the game closed; 1 if that turned the triggers off. early: how often it closed within a
 * minute of script.c's code going in, NULL if the console went down */
int extras_failed(struct settings *s, int *early);

/* ---- patches (patch.c) ---- */
enum patch_rc {
    P_OFF,      /* not asked for */
    P_ON,       /* written and read back */
    P_ALREADY,  /* was already in place */
    P_LATE,     /* the game has already set its resolution */
    P_MISMATCH, /* not the clean 1.32 code: nothing written */
    P_UNREADABLE, /* the game is still loading, or memory access failed */
    P_FAILED,   /* a write didn't stick; undone */
};
/* writes, reads back, tries again; 0 = it's there. 128 bytes at most */
int write_checked(uint32_t pid, uint64_t addr, const uint8_t *data, uint32_t len,
                  const char *what);
int patch_find_base(uint32_t pid, uint64_t *base);
enum patch_rc patch_resolution(uint32_t pid, uint64_t base, const struct res_mode *m);
enum patch_rc patch_fps(uint32_t pid, uint64_t base);
/* 1 = sized as asked, 0 = not sized yet, -1 = sized differently */
int patch_check_size(uint32_t pid, uint64_t base, const struct res_mode *m,
                     uint32_t *w, uint32_t *h);

/* ---- 120 Hz ---- */
/* hz.c: makes the game ask for a 120 Hz output; imports hooked, <= 0: failed */
int hz_install(uint32_t pid, uint64_t base);
/* hz.c: takes the sleeps out of the game's loops */
enum patch_rc patch_120(uint32_t pid, uint64_t base);
/* shellcore.c: lets RDR2 have a 120 Hz output, until the PS5 restarts; it has
 * to be done before the game starts. 0 = done */
int shellcore_allow_120(void);

/* ---- code running in the game: input block, 120 Hz fix (gate.c) ---- */
struct gate {
    uint32_t pid;
    uint64_t ctl; /* 0 = not installed */
};
int gate_install(struct gate *g, uint32_t pid, uint64_t base);
int gate_block(const struct gate *g, int on);
/* show every frame for n screen refreshes */
int gate_hold(const struct gate *g, uint32_t n);

/* ---- code on the game's script thread: adaptive triggers, quicksave; the clock
 * (script.c) ---- */
enum save_state { SAVE_NONE, SAVE_ASKED, SAVE_WAIT, SAVE_BUSY, SAVE_DONE, SAVE_FAILED,
                  SAVE_MISSION, SAVE_REFUSED };
struct script {
    uint32_t pid;
    uint64_t base, ctl; /* ctl: 0 = not installed */
    uint64_t state;     /* the triggers' memory in the game; 0 = they can't be used */
    uint64_t story;     /* the story scripts' numbers */
    uint64_t save_by;   /* a save that hasn't started by then is taken back */
    uint32_t save_frame, saved_at; /* when it is asked for; the game's last save before it */
    uint32_t weapon;    /* what script_report() said last */
    int rc, pad;
};
int script_install(struct script *x, uint32_t pid, uint64_t base);
int script_triggers(const struct script *x, int on);
/* logs the weapon and what the controller answers, when either changes */
void script_report(struct script *x);
enum save_state script_save(struct script *x);
enum save_state script_save_poll(const struct script *x, enum save_state st);
/* the time in the game, in minutes since midnight; -1 = unknown */
int script_clock(uint32_t pid, uint64_t base);

/* ---- menu (menu.c) ---- */
#define BTN_UP 0x10u
#define BTN_RIGHT 0x20u
#define BTN_DOWN 0x40u
#define BTN_LEFT 0x80u
#define BTN_L1 0x400u
#define BTN_R1 0x800u
#define BTN_CIRCLE 0x2000u
#define BTN_CROSS 0x4000u
#define BTN_TOUCH 0x100000u

struct menu {
    int open, row;
    int releasing; /* closed, but the closing button is still down */
    int save;      /* Quicksave was pressed; the caller clears it */
    uint32_t prev;
};
/* what the stats card shows; -1 = unknown */
struct stats {
    int fps, low1, ft_x10; /* 1% low; frame time in 0.1 ms */
    int cpu_pct, cpu_c, gpu_c, gpu_mhz, fan_pct, power_w;
    int mem_mb;
    uint8_t bar[VU_BARS];
    int clock; /* script_clock() */
};
struct status {
    int fps;                /* 0 = unknown */
    int launched;           /* RDR2 is running with the settings below */
    struct settings active; /* what this launch was patched with */
    uint32_t w, h;          /* what it renders; 0 = not known yet */
    enum save_state save;
};
/* returns 1 when a setting changed (save it) */
int menu_input(struct menu *m, uint32_t buttons, struct settings *s);
int menu_blocks_game(const struct menu *m);
/* `stats`: draw the stats card too; NULL = not now */
void menu_render(const struct menu *m, const struct settings *s, const struct status *st,
                 const struct stats *stats, struct vu_screen *out);

/* ---- frame times (frames.c) ---- */
#define FRAMES 1200 /* 10 s at 120 FPS */
struct frames {
    uint16_t ft[FRAMES]; /* a ring of frame times in 0.1 ms */
    uint32_t n;          /* frames so far */
    uint64_t last;       /* when the last one was shown, in us; 0 = not yet */
    uint64_t bar_at;     /* when the current bar started */
    uint32_t bar_worst;
    uint8_t bar[VU_BARS];
};
/* `count` more frames were on screen by now */
void frames_add(struct frames *f, uint64_t now, uint32_t count);
/* fps, low1, ft_x10 and bar of `out`; call it at least every 100 ms */
void frames_view(struct frames *f, uint64_t now, struct stats *out);

/* ---- the display engine and the sensors (sensors.c) ---- */
uint64_t now_us(void);
int fps_sample(void); /* call about once a second; 0 = unknown */
void stats_start(void);
void stats_want(int on);
void stats_get(uint32_t game_pid, struct stats *out); /* call it at least every 100 ms */
