/* mem.c - finding the game and reaching its memory. From
 * armanate/rdr2-60fps-runtime-patcher (GPL-3.0): the write goes through the
 * kernel direct map on firmware that refuses the debug call (>= 8.40).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include "mem.h"
#include "ptwalk.h"
#include "vu.h"

int sceKernelGetAppInfo(pid_t pid, void *info);

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
void proc_lock(void) {
    pthread_mutex_lock(&g_mu);
}
void proc_unlock(void) {
    pthread_mutex_unlock(&g_mu);
}

int proc_read(uint32_t pid, uint64_t addr, void *out, uint32_t len) {
    int rc;
    proc_lock();
    rc = mdbg_copyout((pid_t)pid, (intptr_t)addr, out, len);
    proc_unlock();
    return rc ? -1 : 0;
}

int proc_write(uint32_t pid, uint64_t addr, const void *data, uint32_t len) {
    int rc;
    proc_lock();
    if ((kernel_get_fw_version() & 0xffff0000u) >= 0x08400000u &&
        ptwalk_write(pid, addr, data, len) == PTWALK_OK)
        rc = 0;
    else
        rc = mdbg_copyin((pid_t)pid, data, (intptr_t)addr, len);
    proc_unlock();
    return rc ? -1 : 0;
}

int proc_base(uint32_t pid, uint64_t *base) {
    uint32_t handle;
    intptr_t b = 0;
    proc_lock();
    if (!kernel_dynlib_handle((pid_t)pid, "eboot.bin", &handle))
        b = kernel_dynlib_mapbase_addr((pid_t)pid, handle);
    proc_unlock();
    if (b <= 0)
        return -1;
    *base = (uint64_t)b;
    return 0;
}

uint64_t proc_sym(uint32_t pid, const char *lib, const char *name) {
    uint32_t handle;
    intptr_t a = 0;
    proc_lock();
    if (!kernel_dynlib_handle((pid_t)pid, lib, &handle))
        a = kernel_dynlib_dlsym((pid_t)pid, handle, name);
    proc_unlock();
    return a > 0 ? (uint64_t)a : 0;
}

void sleep_ms(unsigned ms) {
    usleep(ms * 1000u);
}

/* the first "ABCD12345" in the app info: its place differs per firmware */
static int find_titleid(const uint8_t *info, size_t len, char out[16]) {
    size_t i, k;
    for (i = 0; i + 9 <= len; i++) {
        for (k = 0; k < 9; k++) {
            const uint8_t c = info[i + k];
            if (k < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9'))
                break;
        }
        if (k == 9) {
            memcpy(out, info + i, 9);
            out[9] = 0;
            return 0;
        }
    }
    return -1;
}

static int is_rdr2(const char *title) {
    static const char *const ids[] = {"CUSA03041", "CUSA08519", "CUSA08568", "CUSA15698"};
    size_t i;
    for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
        if (!strcmp(title, ids[i]))
            return 1;
    return 0;
}

/* every process, as a row of kinfo_proc; free() it */
static uint8_t *process_list(size_t *size) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    uint8_t *buf;
    *size = 0;
    if (sysctl(mib, 4, NULL, size, NULL, 0))
        return NULL;
    *size += *size / 4; /* the list can grow between the two calls */
    if ((buf = malloc(*size)) && sysctl(mib, 4, buf, size, NULL, 0)) {
        free(buf);
        return NULL;
    }
    return buf;
}

int proc_pid(const char *name) {
    size_t size;
    uint8_t *buf = process_list(&size), *p;
    int pid = -1;
    if (!buf)
        return -1;
    for (p = buf; p + sizeof(int) <= buf + size && pid < 0;) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0)
            break;
        p += ki->ki_structsize;
        if (!strncmp(ki->ki_comm, name, strlen(name)) || !strcmp(ki->ki_tdname, name))
            pid = ki->ki_pid;
    }
    free(buf);
    return pid;
}

int find_game(struct game *g) {
    uint8_t info[0x100], *buf, *p;
    char title[16];
    size_t size;
    memset(g, 0, sizeof(*g));
    if (!(buf = process_list(&size)))
        return -1;
    for (p = buf; p + sizeof(int) <= buf + size;) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0)
            break;
        p += ki->ki_structsize;
        if (strncmp(ki->ki_comm, "eboot.bin", 9) || ki->ki_pid <= 0)
            continue;
        memset(info, 0, sizeof(info));
        if (sceKernelGetAppInfo(ki->ki_pid, info) ||
            find_titleid(info, sizeof(info), title))
            continue;
        /* a music app in the background is an eboot.bin too */
        g->rdr2 = is_rdr2(title);
        if (g->pid && !g->rdr2)
            continue;
        g->pid = (uint32_t)ki->ki_pid;
        memcpy(g->title, title, sizeof(title));
        if (g->rdr2)
            break;
    }
    free(buf);
    return 0;
}

static uint32_t get32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* string value of key in a param.sfo image; out stays "" if it isn't there */
static void sfo_get(const uint8_t *sfo, size_t len, const char *key, char out[16]) {
    uint32_t keys, data, n, i;
    if (len < 20 || memcmp(sfo, "\0PSF", 4))
        return;
    keys = get32(sfo + 8);
    data = get32(sfo + 12);
    n = get32(sfo + 16);
    if (keys > len || data > len || n > (len - 20) / 16)
        return;
    for (i = 0; i < n; i++) {
        const uint8_t *e = sfo + 20 + i * 16;
        const size_t k = keys + (size_t)(e[0] | e[1] << 8);
        const size_t dlen = get32(e + 4), d = (size_t)data + get32(e + 12);
        if (k >= len || strnlen((const char *)sfo + k, len - k) == len - k)
            return;
        if (strcmp((const char *)sfo + k, key))
            continue;
        if (d <= len && dlen <= len - d && dlen && dlen <= 16) {
            memcpy(out, sfo + d, dlen);
            out[dlen - 1] = 0;
        }
        return;
    }
}

void game_version(const char *title, char out[16]) {
    static uint8_t sfo[16384];
    char path[128], a[16] = "", v[16] = "";
    size_t len;
    FILE *f;
    out[0] = 0;
    snprintf(path, sizeof(path), "/system_data/priv/appmeta/%s/param.sfo", title);
    if (!(f = fopen(path, "rb")))
        return;
    len = fread(sfo, 1, sizeof(sfo), f);
    fclose(f);
    sfo_get(sfo, len, "APP_VER", a);
    sfo_get(sfo, len, "VERSION", v);
    strcpy(out, strcmp(a, v) >= 0 ? a : v);
}
