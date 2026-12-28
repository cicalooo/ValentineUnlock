/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>
#include <sys/types.h>
int mdbg_copyout(pid_t pid, intptr_t addr, void *buf, size_t len);
int mdbg_copyin(pid_t pid, const void *buf, intptr_t addr, size_t len);
