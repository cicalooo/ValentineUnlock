/* script.c - puts script_blob.c in the running game: adaptive triggers and quicksave.
 * Also reads the in-game clock. Nothing is written unless every function involved is
 * the 1.32 one. SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "script_blob.h" /* generated: SCRIPT_BLOB, SCRIPT_PLAYER */
#include "script_ctl.h"
#include "vu.h"

#define SCRIPT_BLOB_RVA 0x7548000u /* in the unused zeros after the game code */
#define PLAYER_RVA 0x21bdac0u      /* PLAYER_PED_ID, and the call in it */
#define CALL_RVA 0x21bdad9u
#define ONLINE_RVA 0x2005180u
#define SAVE_STATE_RVA 0x8565c38u  /* how the last save went: 2 = failed */
#define STORY_RVA 0x940f7b8u       /* the story scripts' shared numbers, 8 bytes each */
#define STORY_LOADED_RVA 0x940f9b8u
#define MISSION_RVA 0x86232f0u     /* what GET_MISSION_FLAG returns */
#define FRAME_RVA 0x94b0bfcu
#define HOURS_RVA 0x7bf9db0u       /* the minutes are after it */
#define STATE_RVA 0x9737f00u       /* struct script_state: the end of the last page of its data */
#define LIST_RVA 0x1d00000u        /* the code that lists the game's script functions */
#define LIST_END 0x2500000u
#define SAVE_DELAY 30              /* frames, for the request to get there */
#define SAVE_WAIT_US 10000000u

/* checksums of the functions those addresses were read from */
static struct known {
    uint32_t rva, len, sum;
} KNOWN[] = {
    {0x1dc89a0, 0x1c, 0xee0c3e1c}, /* GET_CLOCK_HOURS, GET_CLOCK_MINUTES */
    {PLAYER_RVA, 0x2e, 0x9b977e00},
    {ONLINE_RVA, 0x6f, 0x5c7b9a5d},
    {0x21e7f10, 0x18d, 0xba1a85bf}, /* keeps SAVE_STATE */
    {0x1f7e780, 0x0d, 0xe897c63b}, /* GET_MISSION_FLAG */
    {0x1f7f9a0, 0x0c, 0x0ae455f2}, /* GET_FRAME_COUNT */
};
#define KNOWN_COUNT (sizeof(KNOWN) / sizeof(KNOWN[0]))

/* the game's name for each script function the triggers ask, and where 1.32 has it.
 * Places from theghostonline1/RDR2-PS5-PORT, checked against the game's own list */
static const struct {
    uint64_t hash;
    uint32_t rva;
} NATIVES[N_COUNT] = {
    [N_PLAYER_ID] = {0x217e9dc48139933d, 0x21bdaa0},
    [N_CONTROL] = {0x7964097fce4c244b, 0x21bcf40},  /* IS_PLAYER_CONTROL_ON */
    [N_PAUSED] = {0x535384d6067ba42e, 0x1ed1c90},   /* IS_PAUSE_MENU_ACTIVE */
    [N_FADED] = {0xf5472c80df2ff847, 0x1dc0120},    /* IS_SCREEN_FADED_OUT */
    [N_LOADING] = {0x71d4bf5890659b0c, 0x1e18590},  /* GET_IS_LOADING_SCREEN_ACTIVE */
    [N_WEAPON] = {0x3a87e44bb9a01d54, 0x23f6170},   /* GET_CURRENT_PED_WEAPON */
    [N_AMMO] = {0x2e1202248937775c, 0x23f50d0},     /* GET_AMMO_IN_CLIP */
    [N_SHOOTING] = {0x34616828cd07f1a1, 0x21125d0}, /* IS_PED_SHOOTING */
    [N_READY] = {0xb80ca294f2f26749, 0x23f7890},    /* IS_PED_WEAPON_READY_TO_SHOOT */
};
_Static_assert(sizeof(struct script_state) <= 0x100, "it ends where the game's data does");

static uint32_t sum32(const uint8_t *p, uint32_t len) { /* FNV-1a */
    uint32_t h = 2166136261u;
    while (len--)
        h = (h ^ *p++) * 16777619u;
    return h;
}

static int is_known(uint32_t pid, uint64_t base, const struct known *k) {
    uint8_t code[0x200];
    return !proc_read(pid, base + k->rva, code, k->len) && sum32(code, k->len) == k->sum;
}

/* does the code from `p` on, `len` bytes, take the address `want`? lea rcx or rdx, [rip+..] */
static int takes(const uint8_t *p, uint32_t len, uint64_t at, uint64_t want) {
    uint32_t i;
    int32_t rel;
    for (i = 0; i < len; i++)
        if (p[i] == 0x48 && p[i + 1] == 0x8d && (p[i + 2] == 0x0d || p[i + 2] == 0x15)) {
            memcpy(&rel, p + i + 3, 4);
            if (at + i + 7 + (uint64_t)(int64_t)rel == want)
                return 1;
        }
    return 0;
}

/* are they all where 1.32 has them? The game lists each as mov rcx, hash; lea rdx,
 * [function], and a few as mov r13, hash with the lea further on */
static int natives_found(uint32_t pid, uint64_t base) {
    enum { STEP = 0x10000, FAR = 0x1000 };
    static uint8_t p[STEP + FAR + 32];
    uint32_t at, i, found = 0;
    uint64_t hash;
    int k;
    for (at = LIST_RVA; at < LIST_END; at += STEP) {
        if (proc_read(pid, base + at, p, sizeof(p)))
            continue;
        for (i = 0; i < STEP; i++) {
            const int near = p[i] == 0x48 && p[i + 1] == 0xb9;
            if (!near && !(p[i] == 0x49 && p[i + 1] == 0xbd))
                continue;
            memcpy(&hash, p + i + 2, 8);
            for (k = 0; k < N_COUNT; k++)
                if (hash == NATIVES[k].hash &&
                    takes(p + i + 10, near ? 1 : FAR, at + i + 10, NATIVES[k].rva))
                    found |= 1u << k;
        }
    }
    for (k = 0; k < N_COUNT; k++)
        if (!(found >> k & 1))
            logmsg("triggers: script function %016llx isn't at 0x%x",
                   (unsigned long long)NATIVES[k].hash, NATIVES[k].rva);
    return found == (1u << N_COUNT) - 1;
}

/* fills in what the triggers need; ctl->state stays 0 if any of it isn't there */
static void find_triggers(uint32_t pid, uint64_t base, struct script_ctl *ctl) {
    static const char *const kernels[] = {"libkernel.sprx", "libkernel_sys.sprx",
                                          "libkernel_web.sprx"};
    uint8_t state[sizeof(struct script_state)];
    size_t i;
    if (!natives_found(pid, base))
        return;
    for (i = 0; i < N_COUNT; i++)
        ctl->native[i] = base + NATIVES[i].rva;
    for (i = 0; i < 3 && !ctl->time; i++)
        ctl->time = proc_sym(pid, kernels[i], "sceKernelGetProcessTime");
    ctl->user = proc_sym(pid, "libSceUserService.sprx", "sceUserServiceGetInitialUser");
    ctl->pad_handle = proc_sym(pid, "libScePad.sprx", "scePadGetHandle");
    ctl->pad_read = proc_sym(pid, "libScePad.sprx", "scePadReadState");
    ctl->pad_effect = proc_sym(pid, "libScePad.sprx", "scePadSetTriggerEffect");
    if (!ctl->time || !ctl->user || !ctl->pad_handle || !ctl->pad_read || !ctl->pad_effect) {
        logmsg("triggers: the game lacks a system function: time %d user %d handle %d read %d "
               "effect %d", !!ctl->time, !!ctl->user, !!ctl->pad_handle, !!ctl->pad_read,
               !!ctl->pad_effect);
        return;
    }
    if (proc_read(pid, base + STATE_RVA, state, sizeof(state)))
        return;
    for (i = 0; i < sizeof(state); i++)
        if (state[i]) {
            logmsg("triggers: the game uses the memory they need");
            return;
        }
    ctl->state = base + STATE_RVA;
}

int script_install(struct script *x, uint32_t pid, uint64_t base) {
    const uint64_t blob = base + SCRIPT_BLOB_RVA, call = base + CALL_RVA;
    uint8_t buf[sizeof(SCRIPT_BLOB)], cur[sizeof(SCRIPT_BLOB)], old[4];
    struct script_ctl ctl = {0};
    int32_t rel;
    size_t i;

    memset(x, 0, sizeof(*x));
    for (i = 0; i < KNOWN_COUNT; i++)
        if (!is_known(pid, base, &KNOWN[i])) {
            logmsg("script: 0x%x isn't the 1.32 code", KNOWN[i].rva);
            return -1;
        }
    if (proc_read(pid, blob, cur, sizeof(cur)) || proc_read(pid, call + 1, old, 4))
        return -1;
    for (i = 0; i < sizeof(cur); i++)
        if (cur[i]) {
            logmsg("script: another patch uses the space it needs");
            return -1;
        }
    memcpy(&rel, old, 4);
    ctl.player = call + 5 + (uint64_t)(int64_t)rel;
    ctl.online = base + ONLINE_RVA;
    ctl.frame = base + FRAME_RVA;
    find_triggers(pid, base, &ctl);
    memcpy(buf, SCRIPT_BLOB, sizeof(buf));
    memcpy(buf, &ctl, sizeof(ctl));
    if (proc_write(pid, blob, buf, sizeof(buf)) || proc_read(pid, blob, cur, sizeof(cur)) ||
        memcmp(cur, buf, sizeof(buf))) {
        logmsg("script: write failed");
        return -1;
    }
    rel = (int32_t)(int64_t)(blob + SCRIPT_PLAYER - (call + 5));
    if (write_checked(pid, call + 1, (const uint8_t *)&rel, 4, "script call")) {
        write_checked(pid, call + 1, old, 4, "undo");
        return -1;
    }
    x->pid = pid;
    x->base = base;
    x->ctl = blob;
    x->state = ctl.state;
    return 0;
}

int script_triggers(const struct script *x, int on) {
    const uint32_t v = on != 0;
    if (!x->state)
        return -1;
    return proc_write(x->pid, x->ctl + offsetof(struct script_ctl, triggers), &v, 4);
}

void script_report(struct script *x) {
    struct script_state s;
    if (!x->state || proc_read(x->pid, x->state, &s, sizeof(s)) ||
        (s.weapon == x->weapon && s.rc == x->rc && s.pad == x->pad))
        return;
    x->weapon = s.weapon;
    x->rc = s.rc;
    x->pad = s.pad;
    logmsg("triggers: weapon %08x, %d rounds, controller %d, last answer 0x%x", s.weapon, s.rounds,
           s.pad - 1, (unsigned)s.rc);
}

/* The story scripts' numbers that matter here. Saving directly writes the last
 * checkpoint again: only the game's autosave script puts the current state in first, the
 * same way the pause menu does. Numbers and what they mean from Halen84's
 * RDR3-Decompiled-Scripts, their place in 1.32 from ricardoofnl/cowboy-menu */
enum { STORY_ASKED = 2, STORY_SAVED_AT = 6, STORY_MODEL = 79 };
#define ARTHUR 0x0d7114c9u
#define JOHN 0x00b69710u

static int story_number(const struct script *x, int n, uint32_t *v) {
    return proc_read(x->pid, x->story + (uint64_t)n * 8, v, 4);
}

enum save_state script_save(struct script *x) {
    struct {
        uint64_t autosave;
        uint32_t frame;
    } __attribute__((packed)) ask;
    uint8_t mission, loaded;
    uint32_t model;
    _Static_assert(offsetof(struct script_ctl, save_frame) ==
                   offsetof(struct script_ctl, autosave) + 8, "written together");
    if (!x->ctl || proc_read(x->pid, x->base + MISSION_RVA, &mission, 1) ||
        proc_read(x->pid, x->base + STORY_LOADED_RVA, &loaded, 1) ||
        proc_read(x->pid, x->base + STORY_RVA, &x->story, 8) ||
        proc_read(x->pid, x->base + FRAME_RVA, &ask.frame, 4))
        return SAVE_FAILED;
    if (mission)
        return SAVE_MISSION;
    if (loaded != 1 || !x->story || story_number(x, STORY_MODEL, &model) ||
        (model != ARTHUR && model != JOHN) || story_number(x, STORY_SAVED_AT, &x->saved_at)) {
        logmsg("quicksave: the story's numbers aren't where 1.32 has them");
        return SAVE_FAILED;
    }
    ask.autosave = x->story + STORY_ASKED * 8;
    x->save_frame = ask.frame += SAVE_DELAY;
    if (proc_write(x->pid, x->ctl + offsetof(struct script_ctl, autosave), &ask, sizeof(ask)))
        return SAVE_FAILED;
    x->save_by = now_us() + SAVE_WAIT_US;
    return SAVE_WAIT;
}

enum save_state script_save_poll(const struct script *x, enum save_state st) {
    const uint32_t never = 0;
    uint32_t bits, saved_at, frame;
    int state;
    if (st != SAVE_WAIT && st != SAVE_BUSY)
        return st;
    if (story_number(x, STORY_ASKED, &bits) || story_number(x, STORY_SAVED_AT, &saved_at) ||
        proc_read(x->pid, x->base + FRAME_RVA, &frame, 4) ||
        proc_read(x->pid, x->base + SAVE_STATE_RVA, &state, 4))
        return SAVE_FAILED;
    if (bits & SAVE_RUNS)
        return SAVE_BUSY;
    if (saved_at != x->saved_at)
        return state == 2 ? SAVE_FAILED : SAVE_DONE;
    if (now_us() <= x->save_by) /* still ahead, or the script waits for a better moment */
        return (int32_t)(frame - x->save_frame) <= 1 || bits & SAVE_ASK ? SAVE_WAIT : SAVE_REFUSED;
    /* take it back, or the game would save at some later moment */
    proc_write(x->pid, x->ctl + offsetof(struct script_ctl, save_frame), &never, 4);
    bits &= ~SAVE_ASK;
    proc_write(x->pid, x->story + STORY_ASKED * 8, &bits, 1);
    return SAVE_REFUSED;
}

int script_clock(uint32_t pid, uint64_t base) {
    int t[2];
    if (!base || !is_known(pid, base, &KNOWN[0]) ||
        proc_read(pid, base + HOURS_RVA, t, sizeof(t)) || t[0] < 0 || t[0] > 23 || t[1] < 0 ||
        t[1] > 59)
        return -1;
    return t[0] * 60 + t[1];
}
