/* Runs inside RDR2 in place of two video calls and asks for a 120 Hz output
 * each time, as ps-patch-system's 120 Hz option does. If the TV or the console
 * says no, nothing changes. Position independent, writes nothing.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "hz_ctl.h"

#define OUTPUT_120HZ 15

__attribute__((section(".ctl"), used, visibility("hidden")))
volatile const struct hz_ctl ctl = {0};

typedef int (*output_fn)(int, uint32_t, const void *, const void *, const void *);

static void ask(int handle) {
    if (handle > 0 && ((output_fn)ctl.supported)(handle, OUTPUT_120HZ, 0, 0, 0) > 0)
        ((output_fn)ctl.configure)(handle, OUTPUT_120HZ, 0, 0, 0);
}

int hz_open(int user, int bus, int index, const void *param) {
    const int handle = ((int (*)(int, int, int, const void *))ctl.open)(user, bus, index, param);
    ask(handle);
    return handle;
}

int hz_buffers(int handle, int start, const void *addrs, int num, const void *attr) {
    ask(handle);
    return ((int (*)(int, int, const void *, int, const void *))ctl.buffers)(
        handle, start, addrs, num, attr);
}
