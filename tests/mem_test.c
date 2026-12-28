/* The SDK reaches other processes through one shared kernel pipe, and swaps this
 * process's rights meanwhile: two threads in there at once take the payload, or
 * the console, down. SPDX-License-Identifier: GPL-3.0-or-later */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

#include "../src/mem.c"

static atomic_int g_inside, g_overlaps, g_calls;

static int sdk_call(void) {
    if (atomic_fetch_add(&g_inside, 1))
        atomic_fetch_add(&g_overlaps, 1);
    atomic_fetch_add(&g_calls, 1);
    usleep(50);
    atomic_fetch_sub(&g_inside, 1);
    return 0;
}

int mdbg_copyout(pid_t p, intptr_t a, void *b, size_t n) { (void)p, (void)a, (void)b, (void)n; return sdk_call(); }
int mdbg_copyin(pid_t p, const void *b, intptr_t a, size_t n) { (void)p, (void)a, (void)b, (void)n; return sdk_call(); }
int ptwalk_write(uint32_t p, uint64_t a, const void *b, uint64_t n) { (void)p, (void)a, (void)b, (void)n; sdk_call(); return PTWALK_RESOLVE_FAILED; }
uint32_t kernel_get_fw_version(void) { return 0x12700001; }
int kernel_dynlib_handle(pid_t p, const char *s, uint32_t *h) { (void)p, (void)s; *h = 1; return sdk_call(); }
intptr_t kernel_dynlib_mapbase_addr(pid_t p, uint32_t h) { (void)p, (void)h; sdk_call(); return 0x400000; }
intptr_t kernel_dynlib_dlsym(pid_t p, uint32_t h, const char *s) { (void)p, (void)h, (void)s; sdk_call(); return 0x1234; }
int sceKernelGetAppInfo(pid_t p, void *i) { (void)p, (void)i; return -1; }
int sysctl(const int *m, unsigned n, void *o, size_t *l, const void *w, size_t k) { (void)m, (void)n, (void)o, (void)l, (void)w, (void)k; return -1; }

static void *use(void *arg) {
    const long kind = (long)arg;
    uint64_t v = 0;
    int i;
    for (i = 0; i < 200; i++) {
        if (kind == 0)
            proc_read(1, 0x400000, &v, 8);
        else if (kind == 1)
            proc_write(1, 0x400000, &v, 8);
        else if (kind == 2)
            proc_base(1, &v);
        else if (kind == 3)
            proc_sym(1, "lib", "name");
        else { /* loading the menu calls the SDK directly */
            proc_lock();
            sdk_call();
            proc_unlock();
        }
    }
    return NULL;
}

int main(void) {
    pthread_t th[5];
    long i;
    for (i = 0; i < 5; i++)
        pthread_create(&th[i], NULL, use, (void *)i);
    for (i = 0; i < 5; i++)
        pthread_join(th[i], NULL);
    if (g_overlaps || g_calls != 200 * 8) {
        printf("FAIL mem_test: %d of %d calls overlapped\n", g_overlaps, g_calls);
        return 1;
    }
    puts("memory access tests passed");
    return 0;
}
