/* The injector's calls main.c needs. SPDX-License-Identifier: GPL-3.0-or-later */
#include "menu_wire.h"
#include "shellui_injector.hpp"

#include <cstdio>

extern "C" int overlay_ensure(void) {
    return common_fps::ps5::ensure_shellui_renderer() ? 1 : 0;
}

extern "C" int overlay_shellui_pid(void) {
    return common_fps::ps5::observe_shellui_pid();
}

/* 1: this system UI already runs the renderer of another version, which can't
 * be taken out; a second one next to it would fight over the same hook */
extern "C" int overlay_stale(int shellui) {
    int pid = -1, protocol = 0;
    std::FILE* fp = std::fopen("/system_tmp/valentineunlock_ui.pid", "r");
    if (!fp)
        return 0;
    (void)std::fscanf(fp, "%d %d", &pid, &protocol);
    std::fclose(fp);
    return pid == shellui && protocol != VU_PROTOCOL;
}
