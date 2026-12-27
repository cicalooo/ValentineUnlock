/* Runs inside RDR2 in place of its controller reads. Position independent, no
 * libraries; it can only read its control block (the page isn't writable from
 * the game). SPDX-License-Identifier: GPL-3.0-or-later */
#include "gate_ctl.h"

#define PAD_DATA_SIZE 0x78 /* ScePadData */
#define R1_TOUCH 0x100800u

__attribute__((section(".ctl"), used, visibility("hidden")))
volatile const struct gate_ctl ctl = {0};

static void filter(uint8_t *d) {
    uint32_t *buttons = (uint32_t *)d;
    int i;
    if (ctl.block) {
        *buttons = 0;
        for (i = 4; i < 8; i++)
            d[i] = 0x80; /* sticks centred */
        d[8] = d[9] = 0; /* triggers */
        d[0x34] = 0;     /* touches */
    } else if ((*buttons & R1_TOUCH) == R1_TOUCH) {
        *buttons &= ~R1_TOUCH; /* the menu shortcut */
    }
}

static void fix_rate(void) {
    const uint32_t n = ctl.vblanks;
    if (n)
        ((int (*)(int, int))ctl.set_rate)(*(const int *)ctl.handle, (int)n - 1);
}

int gate_read_state(int handle, uint8_t *data) {
    const int rc = ((int (*)(int, uint8_t *))ctl.read_state)(handle, data);
    if (rc >= 0)
        filter(data);
    fix_rate();
    return rc;
}

int gate_read(int handle, uint8_t *data, int num) {
    const int rc = ((int (*)(int, uint8_t *, int))ctl.read)(handle, data, num);
    int i;
    for (i = 0; i < rc; i++)
        filter(data + i * PAD_DATA_SIZE);
    fix_rate();
    return rc;
}
