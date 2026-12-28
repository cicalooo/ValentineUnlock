/* config.c - settings.txt, the resolution list and the launch guard.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#include "vu.h"

/* help: two lines of 46 characters */
const struct res_mode RES_MODES[RES_COUNT] = {
    [RES_4K_CB] = {"4k_checkerboard", "4K checkerboard",
                   "The game's PS4 Pro 4K mode, on any TV.", 3840, 2160, 1},
    [RES_1080P] = {"1080p", "1080p native", "The lightest: the one for 120 Hz.",
                   1920, 1080, 0},
    [RES_DEFAULT] = {"game_default", "Game default",
                     "Not patched: 1080p, or 4K checkerboard\non a 4K TV.", 0, 0, 0},
};

void settings_default(struct settings *s) {
    memset(s, 0, sizeof(*s));
    s->fps = 60;
    s->res = RES_4K_CB;
    s->triggers = 1;
}

int settings_load(struct settings *s, const char *path) {
    char line[128];
    FILE *f = fopen(path, "r");
    settings_default(s);
    if (!f)
        return -1;
    while (fgets(line, sizeof(line), f)) {
        char *val = strchr(line, '=');
        int i, v;
        if (line[0] == '#' || !val)
            continue;
        *val++ = 0;
        val[strcspn(val, " \t\r\n")] = 0;
        v = atoi(val);
        if (!strcmp(line, "fps"))
            s->fps = v == 120 || v == 0 ? v : 60;
        else if (!strcmp(line, "fps60")) /* 0.1.0 */
            s->fps = v ? 60 : 0;
        else if (!strcmp(line, "stats"))
            s->stats = v != 0;
        else if (!strcmp(line, "triggers"))
            s->triggers = v != 0;
        else if (!strcmp(line, "extras_pending"))
            s->extras_pending = v != 0;
        else if (!strcmp(line, "120hz_pending"))
            s->hz_pending = v != 0;
        else if (!strcmp(line, "safe_mode"))
            s->safe = v > SAFE_OFF && v < SAFE_COUNT ? v : SAFE_OFF;
        else if (!strcmp(line, "launch_pending"))
            s->pending = v != 0;
        else if (!strcmp(line, "menu_in_any_game"))
            s->menu_any_game = v != 0;
        else if (!strcmp(line, "resolution"))
            for (i = 0; i < RES_COUNT; i++)
                if (!strcmp(val, RES_MODES[i].key))
                    s->res = i;
    }
    fclose(f);
    return 0;
}

int settings_save(const struct settings *s, const char *path) {
    char tmp[256], *slash;
    FILE *f;
    int i, bad, dir;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (!(f = fopen(tmp, "w")))
        return -1;
    fprintf(f, "# ValentineUnlock. In RDR2: R1 + touchpad opens the menu.\n"
               "# 60, 120 (120 Hz mode), or 0 for the game's own 30\nfps=%d\n# resolution:", s->fps);
    for (i = 0; i < RES_COUNT; i++)
        fprintf(f, " %s", RES_MODES[i].key);
    fprintf(f, "\nresolution=%s\n"
               "# 1 = a DualSense's triggers feel like the weapon in hand\ntriggers=%d\n"
               "# 1 = FPS, temperatures and power at the top left\nstats=%d\n"
               "# 0 = off, 1 = 60 FPS only, 2 = nothing (set after failed launches)\n"
               "safe_mode=%d\n"
               "# 1 = open the menu in any game, to try it without RDR2\n"
               "menu_in_any_game=%d\n"
               "# written by ValentineUnlock\nlaunch_pending=%d\n120hz_pending=%d\n"
               "extras_pending=%d\n",
            RES_MODES[s->res].key, s->triggers, s->stats, s->safe,
            s->menu_any_game, s->pending, s->hz_pending, s->extras_pending);
    /* launch_pending has to survive a console crash moments later: flush the
     * file, swap it in, then flush the folder */
    bad = fflush(f) || fsync(fileno(f));
    if (fclose(f) || bad || rename(tmp, path))
        return -1;
    if ((slash = strrchr(tmp, '/')))
        *slash = 0;
    if (slash && (dir = open(tmp, O_RDONLY)) >= 0) {
        fsync(dir);
        close(dir);
    }
    return 0;
}

int guard_failed(struct settings *s) {
    if (!s->pending)
        return 0;
    s->pending = 0;
    if (s->safe == SAFE_NOTHING)
        return 0;
    /* with only the 60fps patch in, there's nothing in between to try */
    s->safe = s->safe == SAFE_OFF && s->fps &&
                      (RES_MODES[s->res].w || s->fps == 120)
                  ? SAFE_FPS_ONLY
                  : SAFE_NOTHING;
    return 1;
}

int extras_failed(struct settings *s, int *early) {
    const int on = s->triggers;
    if (!s->extras_pending)
        return 0;
    s->extras_pending = 0;
    if (early && !(*early)++) /* quitting early looks the same: once is fine */
        return 0;
    s->triggers = 0;
    return on;
}
