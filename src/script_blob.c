/* Runs inside RDR2, on its script thread, each time a script asks who the player
 * is: many times a frame. Once a frame it gives the DualSense's triggers the feel
 * of the weapon in the player's hand; in the one frame it is told to, it asks the
 * game's autosave script for a save. Position independent.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "script_ctl.h"
#include "trigger_data.h"

#define DRAW_US 900000u    /* a bow is drawn in about that time */
#define RATTLE_US 250000u  /* an automatic gun has stopped after that */
#define AGAIN_US 1000000u  /* send it all again, for a controller that was away */
#define SLOW_US 50000u     /* between two changes that don't have to be at once */

__attribute__((section(".ctl"), used, visibility("hidden")))
volatile const struct script_ctl ctl = {0};

struct native {
    uint64_t *ret;
    uint32_t argc, pad;
    const uint64_t *args;
    uint64_t more[32]; /* the game's own notes */
};

/* the compiler wants it */
void *memset(void *d, int c, unsigned long n) {
    void *at = d;
    __asm__ volatile("rep stosb" : "+D"(at), "+c"(n) : "a"(c) : "memory");
    return d;
}

static int call(uint64_t fn, uint32_t argc, const uint64_t *args) {
    uint64_t ret[4] = {0};
    struct native c = {ret, argc, 0, args, {0}};
    ((void (*)(struct native *))fn)(&c);
    return (int)ret[0];
}

static int ask(int n, uint64_t arg) {
    const uint64_t args[16] = {arg};
    return call(ctl.native[n], n == N_CONTROL || n == N_SHOOTING || n == N_READY, args);
}

static int online(void) {
    const uint64_t none[16] = {0};
    return call(ctl.online, 0, none);
}

/* ---- the triggers ---- */

enum { L2, R2 };
enum { FX_OFF, FX_VIBRATION = 3, FX_ZONES = 4 };
struct effect { /* scePadSetTriggerEffect's */
    uint8_t mask, pad[7];
    struct {
        uint32_t mode, pad;
        uint8_t p[48];
    } c[2];
};

static const struct gun *find_gun(uint32_t hash) {
    unsigned i;
    for (i = 0; i < GUN_COUNT; i++)
        if (GUNS[i].hash == hash)
            return &GUNS[i];
    return 0;
}

static void zones(struct trigger_fx *fx, const uint8_t strength[10]) {
    int i;
    for (i = 0; i < 10; i++)
        if ((fx->p[i] = strength[i]))
            fx->mode = FX_ZONES;
}

/* the same all the way down, after a bit of slack */
static void even(struct trigger_fx *fx, uint8_t strength) {
    int i;
    fx->mode = FX_ZONES;
    for (i = 1; i < 10; i++)
        fx->p[i] = strength;
}

/* how far a bow or a rope is drawn, 0 to DRAW_US; -1 = R2 isn't held */
static int64_t drawn(struct script_state *s, uint64_t now) {
    uint8_t pad[0x100] = {0};
    if (((int (*)(int, void *))ctl.pad_read)(s->pad - 1, pad) || pad[9] <= 24) {
        s->draw_us = 0;
        return -1;
    }
    if (!s->draw_us)
        s->draw_us = now;
    return now - s->draw_us < DRAW_US ? (int64_t)(now - s->draw_us) : DRAW_US;
}

/* what both should feel like now; returns the step of the shot that R2 has */
static uint32_t feel(struct script_state *s, int ped, uint64_t now, struct trigger_fx want[2]) {
    uint32_t weapon[2] = {0}; /* the game's numbers may be 8 bytes */
    int rounds[2] = {0}, shooting, counted, empty, work;
    const uint64_t in_hand[16] = {(uint64_t)ped, (uint64_t)weapon, 1};
    const struct gun *g;
    uint64_t since;
    uint32_t step;

    if (!call(ctl.native[N_WEAPON], 5, in_hand))
        weapon[0] = 0;
    if (weapon[0] != s->weapon) {
        s->weapon = weapon[0];
        s->rounds = -1;
        s->shot_us = s->draw_us = 0;
    }
    if (!(g = find_gun(weapon[0])))
        return 0;
    {
        const uint64_t clip[16] = {(uint64_t)ped, (uint64_t)rounds, weapon[0]};
        counted = call(ctl.native[N_AMMO], 3, clip);
    }
    shooting = ask(N_SHOOTING, (uint64_t)ped) != 0;
    if (shooting && (!s->shooting || g->kind == AUTO || (counted && rounds[0] < s->rounds)))
        s->shot_us = now;
    s->shooting = shooting;
    s->rounds = counted ? rounds[0] : -1;
    empty = counted && !rounds[0];

    zones(&want[L2], g->aim);
    since = now - s->shot_us;
    step = g->kind == AUTO ? since >= RATTLE_US
           : g->kick_ms && since < 7000u * g->kick_ms ? (uint32_t)since / (1000u * g->kick_ms) : 7;
    if (s->shot_us && step < 7 && g->kick[step]) {
        want[R2].mode = FX_VIBRATION;
        want[R2].p[1] = g->kick[step];
        want[R2].p[2] = g->kick_hz;
        return step + 1;
    }
    if (g->kind == BOW || g->kind == ROPE) {
        const int64_t t = drawn(s, now), more = g->tense - g->slack;
        if (t >= 0 || g->kind == BOW) {
            even(&want[R2], (uint8_t)(g->slack + (t > 0 ? more * t / DRAW_US : 0)));
            return 0;
        }
    }
    if (empty && g->dead) {
        even(&want[R2], 1);
        return 0;
    }
    work = !empty && g->work[1] && !ask(N_READY, (uint64_t)ped);
    zones(&want[R2], work ? g->work : g->pull);
    return 0;
}

static void triggers(int ped) {
    struct script_state *s = (struct script_state *)ctl.state;
    struct trigger_fx want[2] = {0};
    struct effect e = {0};
    uint32_t frame, kick = 0;
    uint64_t now;
    int i, k, user;

    if (!s || (frame = *(const uint32_t *)ctl.frame) == s->frame)
        return;
    s->frame = frame;
    if (!ctl.triggers && !s->now[L2].mode && !s->now[R2].mode)
        return;
    now = ((uint64_t(*)(void))ctl.time)();
    if (!s->pad) {
        if (now < s->pad_us)
            return;
        s->pad_us = now + AGAIN_US;
        if (((int (*)(int *))ctl.user)(&user) ||
            (i = ((int (*)(int, int, int))ctl.pad_handle)(user, 0, 0)) < 0)
            return;
        s->pad = i + 1;
    }
    if (ctl.triggers && ped && !online() && ask(N_CONTROL, (uint64_t)ask(N_PLAYER_ID, 0)) &&
        !ask(N_PAUSED, 0) && !ask(N_FADED, 0) && !ask(N_LOADING, 0))
        kick = feel(s, ped, now, want);

    for (i = 0; i < 2; i++) {
        const int same = want[i].all[0] == s->now[i].all[0] && want[i].all[1] == s->now[i].all[1];
        const int at_once = !want[i].mode || (i == R2 && kick != s->kick);
        const uint64_t since = now - s->sent_us[i];
        if (same ? !want[i].mode || since < AGAIN_US : !at_once && since < SLOW_US)
            continue;
        s->now[i] = want[i];
        s->sent_us[i] = now;
        e.mask |= (uint8_t)(1 << i);
        e.c[i].mode = want[i].mode;
        for (k = 0; k < 10; k++)
            e.c[i].p[k] = want[i].p[k];
    }
    s->kick = kick;
    if (!e.mask || !(s->rc = ((int (*)(int, const void *))ctl.pad_effect)(s->pad - 1, &e)))
        return;
    /* refused: look for the controller again in a second, and send everything */
    s->now[L2].mode = s->now[R2].mode = ~0u;
    s->sent_us[L2] = s->sent_us[R2] = 0;
    s->pad = 0;
    s->pad_us = now + AGAIN_US;
}

int script_player(void *info) {
    const int ped = ((int (*)(void *))ctl.player)(info);
    triggers(ped);
    if (ped && ctl.save_frame && *(const uint32_t *)ctl.frame == ctl.save_frame && !online()) {
        uint32_t *asked = (uint32_t *)ctl.autosave;
        if (!(*asked & (SAVE_ASK | SAVE_RUNS)))
            *asked |= SAVE_ASK;
    }
    return ped;
}
