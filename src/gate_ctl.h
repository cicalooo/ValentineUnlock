/* Control block at the start of the stub gate.c puts in the game.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>

struct gate_ctl {
    uint64_t read_state; /* the game's own scePadReadState */
    uint64_t read;       /* scePadRead */
    uint64_t set_rate;   /* sceVideoOutSetFlipRate */
    uint64_t handle;     /* where the game keeps its video handle */
    uint32_t block;      /* 1: the game sees an untouched controller */
    uint32_t vblanks;    /* n > 0: hold every frame for n screen refreshes */
};
