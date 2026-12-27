/* Control block at the start of the stub hz.c puts in the game.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>

struct hz_ctl { /* the game's own libSceVideoOut functions */
    uint64_t open;      /* sceVideoOutOpen */
    uint64_t buffers;   /* sceVideoOutRegisterBuffers */
    uint64_t supported; /* sceVideoOutIsOutputSupported */
    uint64_t configure; /* sceVideoOutConfigureOutput */
};
