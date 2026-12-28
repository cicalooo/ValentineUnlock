/* What script.c and the code it puts in the game share.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>

/* bits of that number */
#define SAVE_ASK 1u
#define SAVE_RUNS 2u

/* the game's script functions the triggers ask */
enum { N_PLAYER_ID, N_CONTROL, N_PAUSED, N_FADED, N_LOADING, N_WEAPON, N_AMMO, N_SHOOTING, N_READY,
       N_COUNT };

/* at the start of the code; the game can't write here */
struct script_ctl {
    uint64_t player;     /* the function the changed call went to */
    uint64_t online;     /* NETWORK_IS_SESSION_STARTED */
    uint64_t frame;      /* where it counts frames */
    uint64_t autosave;   /* the number the game's autosave script looks at */
    uint32_t save_frame; /* ask it for a save in this frame */
    uint32_t triggers;   /* 1: adaptive triggers */
    uint64_t state;      /* struct script_state; 0 = no triggers */
    uint64_t native[N_COUNT];
    uint64_t time;       /* sceKernelGetProcessTime */
    uint64_t user;       /* sceUserServiceGetInitialUser */
    uint64_t pad_handle; /* scePadGetHandle */
    uint64_t pad_read;   /* scePadReadState */
    uint64_t pad_effect; /* scePadSetTriggerEffect */
};

struct trigger_fx {
    union {
        struct {
            uint32_t mode;
            uint8_t p[12];
        };
        uint64_t all[2];
    };
};

/* what the triggers remember, in memory of the game's that it doesn't use; all 0 at first */
struct script_state {
    uint32_t frame;      /* the last one they looked at */
    uint32_t weapon;     /* in the player's hand */
    int32_t rounds;      /* in it; -1 = unknown */
    int32_t shooting;
    int32_t pad;         /* the controller's handle + 1; 0 = not known */
    int32_t rc;          /* what it said to the last effect */
    uint32_t kick;       /* the shot's step that R2 has, from 1; 0 = none */
    uint32_t reserved;
    uint64_t pad_us;     /* when to look for it again */
    uint64_t shot_us, draw_us; /* the last shot; since when R2 is held */
    uint64_t sent_us[2]; /* L2, R2 */
    struct trigger_fx now[2];
};
