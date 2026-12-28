/* FreeBSD's, which Linux doesn't have. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stddef.h>
enum { CTL_KERN = 1, KERN_PROC = 14, KERN_PROC_PROC = 8 };
int sysctl(const int *mib, unsigned n, void *old, size_t *oldlen, const void *new_, size_t newlen);
