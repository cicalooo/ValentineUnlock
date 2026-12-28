/* what mem.c needs of the SDK, for mem_test.c. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>
#include <sys/types.h>
uint32_t kernel_get_fw_version(void);
int kernel_dynlib_handle(pid_t pid, const char *name, uint32_t *handle);
intptr_t kernel_dynlib_mapbase_addr(pid_t pid, uint32_t handle);
intptr_t kernel_dynlib_dlsym(pid_t pid, uint32_t handle, const char *sym);
