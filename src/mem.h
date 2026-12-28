/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>

struct game {
    uint32_t pid; /* 0: no game is running */
    int rdr2;
    char title[16];
};
/* RDR2 if it runs, else any other game; -1: no process list */
int find_game(struct game *g);
int proc_pid(const char *name); /* -1: not running */
/* proc_* take this lock themselves. Hold it around anything else that calls the
 * SDK's kernel_* or mdbg_* while both threads run: they all share one kernel pipe,
 * and two calls at once crash the payload */
void proc_lock(void);
void proc_unlock(void);
void game_version(const char *title, char out[16]); /* "" if unknown */
