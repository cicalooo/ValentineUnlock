/* FreeBSD's, as far as mem.c needs it. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
struct kinfo_proc {
    int ki_structsize, ki_pid;
    char ki_comm[20], ki_tdname[17];
};
