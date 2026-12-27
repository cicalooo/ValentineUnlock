/* Runs on a PC. A fake 1.32 game is mapped at its real addresses, patched by
 * the real code, and the patched instructions are then executed.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include <elf.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "gate_blob.h"
#include "dynlib.h"
#include "gate_ctl.h"
#include "hz_blob.h"
#include "sites120.h"
#include "vu.h"

/* the clean code, as the game has it: the tests need the same tables */
#include "../src/patch.c"

#define BASE 0x400000ull
#define SPAN 0x9400000ull
#define PLT 0x6f5dd60ull  /* where the published call bytes point */
#define GOT 0x6f70000ull
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __func__, __LINE__, #c); exit(1); } } while (0)

static uint8_t *at(uint64_t rva) { return (uint8_t *)(BASE + rva); }

/* ---- the console, faked ---- */
static int g_writes, g_fail_after = -1, g_no_pad;
static struct { uint64_t addr; uint32_t len; } g_log[64];
int proc_read(uint32_t pid, uint64_t a, void *out, uint32_t len) {
    (void)pid;
    if (a < BASE || a + len > BASE + SPAN)
        return -1;
    memcpy(out, (void *)a, len);
    return 0;
}
int proc_write(uint32_t pid, uint64_t a, const void *d, uint32_t len) {
    (void)pid;
    if (g_fail_after >= 0 && g_writes >= g_fail_after && g_writes < g_fail_after + 3) {
        g_writes++;
        return -1;
    }
    if (g_writes < 64) {
        g_log[g_writes].addr = a;
        g_log[g_writes].len = len;
    }
    g_writes++;
    memcpy((void *)a, d, len);
    return 0;
}
int proc_base(uint32_t pid, uint64_t *b) { (void)pid; *b = BASE; return 0; }
void sleep_ms(unsigned ms) { (void)ms; }
void logmsg(const char *f, ...) { (void)f; }

/* ---- the game's imports ---- */
static int g_handle, g_rate = -1;
static uint8_t g_pad_in[2][0x78];
static int fake_set_rate(int h, int r) { g_handle = h; g_rate = r; return 0; }
static int fake_read_state(int h, uint8_t *d) { (void)h; memcpy(d, g_pad_in[0], 0x78); return 0; }
static int fake_read(int h, uint8_t *d, int n) { (void)h; (void)n; memcpy(d, g_pad_in, sizeof(g_pad_in)); return 2; }
static int g_open_ret = 5, g_has_120 = 1, g_asked, g_mode;
static int fake_open(int u, int b, int i, const void *p) { return p == &g_handle && u == 1 && b == 2 && i == 3 ? g_open_ret : -9; }
static int fake_buffers(int h, int s, const void *a, int n, const void *t) { return h == 5 && s == 1 && a == &g_handle && n == 3 && t == &g_rate ? 44 : -9; }
static int fake_supported(int h, uint32_t m, const void *a, const void *b, const void *c) { return h == 5 && m == 15 && !a && !b && !c ? g_has_120 : -1; }
static int fake_configure(int h, uint32_t m, const void *a, const void *b, const void *c) { (void)a; (void)b; (void)c; g_asked = h; g_mode = (int)m; return 0; }
uint64_t proc_sym(uint32_t pid, const char *lib, const char *name) {
    (void)pid;
    if (!strcmp(lib, "libSceVideoOut.sprx"))
        return !strcmp(name, "sceVideoOutOpen")               ? (uint64_t)fake_open
               : !strcmp(name, "sceVideoOutRegisterBuffers")   ? (uint64_t)fake_buffers
               : !strcmp(name, "sceVideoOutIsOutputSupported") ? (uint64_t)fake_supported
               : !strcmp(name, "sceVideoOutConfigureOutput")   ? (uint64_t)fake_configure : 0;
    CHECK(!strcmp(lib, "libScePad.sprx"));
    if (g_no_pad)
        return 0;
    return !strcmp(name, "scePadReadState") ? (uint64_t)fake_read_state : (uint64_t)fake_read;
}

/* ---- the kernel's import table of the game ---- */
#define KERNEL 0xffff800000000000ul
static char g_strings[64];
static Elf64_Sym g_syms[3];
static Elf64_Rela g_relas[2];
static struct { unsigned long list[2], sysvec; unsigned refs; unsigned long size, sym, symlen, str, strlen_, plt, pltlen, rela, relalen; } g_dynsec;
char *nid_encode(const char *sym, char buf[12]) { snprintf(buf, 12, "%-11.11s", sym + 11); return buf; }
int kernel_copyout(unsigned long k, void *u, unsigned long len) { memcpy(u, (void *)(k & ~KERNEL), len); return 0; }
int kernel_dynlib_handle(int pid, const char *name, uint32_t *h) { (void)pid; CHECK(!strcmp(name, "eboot.bin")); *h = 0; return 0; }
int kernel_dynlib_obj(int pid, unsigned h, dynlib_obj_t *o) {
    (void)pid; (void)h;
    memset(o, 0, sizeof(*o));
    o->mapbase = BASE;
    o->mapsize = SPAN;
    o->dynsec = KERNEL | (unsigned long)&g_dynsec;
    return 0;
}

static int g_yields;
static void fake_yield(void) { g_yields++; }

static void import(int n, uint64_t fn) { /* a PLT entry and its table slot */
    uint8_t *p = (uint8_t *)(PLT + (uint64_t)n * 16);
    const uint64_t slot = GOT + (uint64_t)(n + 8) * 8;
    const int32_t rel = (int32_t)(slot - ((uint64_t)p + 6));
    memcpy(p, "\xff\x25", 2);
    memcpy(p + 2, &rel, 4);
    memcpy(p + 6, "\x68\0\0\0\0\xe9\0\0\0\0", 10);
    memcpy((void *)slot, &fn, 8);
}

static void fresh_game(void) {
    CHECK(mmap((void *)BASE, SPAN, PROT_READ | PROT_WRITE | PROT_EXEC,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == (void *)BASE);
    memcpy(at(FPS_RVA - 32), FPS_CTX, 64);
    memcpy(at(SCALE_RVA - 32), SCALE_CTX, 64);
    memcpy(at(SIZE_RVA - 32), SIZE_CTX, 64);
    memcpy(at(SNAP_RVA - 32), SNAP_CTX, 64);
    import(0, (uint64_t)fake_set_rate);
    import(-3, (uint64_t)fake_read_state);
    import(40, (uint64_t)fake_read);
    import(-19, (uint64_t)fake_yield); /* what the sleeps turn into */
    import(5, (uint64_t)fake_open);
    import(6, (uint64_t)fake_buffers);
    nid_encode("sceVideoOutOpen", g_strings + 1);
    nid_encode("sceVideoOutRegisterBuffers", g_strings + 20);
    for (int i = 0; i < 2; i++) {
        g_syms[i + 1].st_name = i ? 20 : 1;
        g_relas[i].r_offset = GOT + (uint64_t)(5 + i + 8) * 8 - BASE;
        g_relas[i].r_info = ELF64_R_INFO((uint64_t)i + 1, R_X86_64_JUMP_SLOT);
    }
    g_dynsec.sym = KERNEL | (unsigned long)g_syms;
    g_dynsec.symlen = sizeof(g_syms);
    g_dynsec.str = KERNEL | (unsigned long)g_strings;
    g_dynsec.strlen_ = sizeof(g_strings);
    g_dynsec.plt = KERNEL | (unsigned long)g_relas;
    g_dynsec.pltlen = sizeof(g_relas);
    for (int i = 0; i < 217; i++) { /* mov edi, 10000; call (a sleep) */
        memcpy(at(SLEEP_SITES[i]), "\xbf\x10\x27\0\0\xe8\1\2\3\4", 10);
        *at(SLEEP_SITES[i] + 10) = 0x5a;
    }
    memcpy(at(0x53ebd10), "\x41\xb9\1\0\0\0\x5a", 7);
    memcpy(at(0x5453102), "\x41\xb9\1\0\0\0\x5a", 7);
    *(int *)at(0x91c09f0) = 77; /* the video handle */
    g_writes = 0;
    g_fail_after = -1;
    g_no_pad = 0;
    g_rate = -1;
}

/* run game code from `from` until `to`, with r12 = node */
static void run(uint64_t from, uint64_t to, uint8_t *node) {
    *at(to) = 0xc3;
    __asm__ volatile("mov %1, %%r12\n sub $136, %%rsp\n call *%0\n add $136, %%rsp\n"
                     : : "r"(BASE + from), "r"(node)
                     : "r12", "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11",
                       "memory", "cc");
}
static uint32_t rd(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }

/* ---- tests ---- */
/* mov eax,[interval] ... call sceVideoOutSetFlipRate */
static void run_flip_code(uint32_t interval) {
    int32_t rel;
    memcpy(&rel, at(0x5453018) + 2, 4);
    memcpy(at(0x5453018 + 6 + (int64_t)rel), &interval, 4);
    g_rate = -1;
    run(0x5453018, 0x5453031, NULL);
    CHECK(g_handle == 77);
}

static void test_fps(void) {
    fresh_game();
    run_flip_code(2);
    CHECK(g_rate == 1); /* unpatched: every frame for two refreshes, 30 fps */
    fresh_game();
    CHECK(patch_fps(1, BASE) == P_ON);
    CHECK(g_writes == 1 && g_log[0].addr == 0x5853029 && g_log[0].len == 3);
    run_flip_code(2);
    CHECK(g_rate == 0); /* patched: every refresh */

    fresh_game();
    CHECK(patch_fps(1, BASE) == P_ON && patch_fps(1, BASE) == P_ALREADY && g_writes == 1);
    fresh_game();
    at(FPS_RVA)[10] ^= 1; /* another version */
    CHECK(patch_fps(1, BASE) == P_MISMATCH && g_writes == 0);
    fresh_game();
    g_fail_after = 0;
    CHECK(patch_fps(1, BASE) == P_FAILED && !memcmp(at(FPS_RVA - 32), FPS_CTX, 64));
}

static void test_resolution(void) {
    uint8_t node[0x400];
    int r;
    for (r = 0; r < RES_DEFAULT; r++) {
        const struct res_mode *m = &RES_MODES[r];
        fresh_game();
        CHECK(patch_resolution(1, BASE, m) == P_ON);
        CHECK(at(SNAP_RVA)[0] == 0xeb);
        /* caves are written before anything jumps to them */
        CHECK(g_log[0].addr == BASE + SIZE_CAVE);
        CHECK(!m->scale || g_log[1].addr == BASE + SCALE_CAVE);

        /* a 1080p TV, then a 4K one with checkerboard already on */
        for (int tv = 0; tv < 2; tv++) {
            memset(node, 0, sizeof(node));
            *(uint32_t *)(node + 0x1bc) = tv ? 3840 : 1920;
            *(uint32_t *)(node + 0x1c0) = tv ? 2160 : 1080;
            node[0xe9] = (uint8_t)tv;
            node[0xe8] = node[0xea] = 0x5a;
            run(SIZE_RVA, SIZE_RESUME, node);
            CHECK(rd(node + 0x1bc) == m->w && rd(node + 0x1c0) == m->h);
            CHECK(node[0xe9] == m->cb && node[0xe8] == 0x5a && node[0xea] == 0x5a);
            CHECK(rd(at(VIDEO_RVA)) == m->w && rd(at(VIDEO_RVA + 4)) == m->h);
            *(uint32_t *)(node + 0x13c) = 0;
            run(SCALE_RVA, SCALE_RESUME, node);
            CHECK(rd(at(INDEX_RVA)) == m->scale && rd(node + 0x13c) == m->scale);
        }
    }

    /* twice is the same as once; another mode needs a restart */
    fresh_game();
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_1440P]) == P_ON);
    r = g_writes;
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_1440P]) == P_ALREADY);
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_1080P]) == P_LATE && g_writes == r);
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_DEFAULT]) == P_OFF && g_writes == r);

    fresh_game(); /* the game was faster */
    *(uint32_t *)at(SIZES_RVA + 20) = 1080;
    CHECK(patch_resolution(1, BASE, &RES_MODES[0]) == P_LATE && g_writes == 0);
    fresh_game(); /* one byte off anywhere: nothing is written */
    at(SNAP_RVA)[-5] ^= 1;
    CHECK(patch_resolution(1, BASE, &RES_MODES[0]) == P_MISMATCH && g_writes == 0);
    fresh_game();
    *at(TAIL_RVA + 5) = 1;
    CHECK(patch_resolution(1, BASE, &RES_MODES[0]) == P_MISMATCH && g_writes == 0);

    /* a write that fails halfway leaves the original code */
    for (r = 0; r < 5; r++) {
        fresh_game();
        g_fail_after = r;
        CHECK(patch_resolution(1, BASE, &RES_MODES[RES_1620P_CB]) == P_FAILED);
        CHECK(!memcmp(at(SNAP_RVA - 32), SNAP_CTX, 64));
        CHECK(!memcmp(at(SIZE_RVA - 32), SIZE_CTX, 64));
        CHECK(!memcmp(at(SCALE_RVA - 32), SCALE_CTX, 64));
    }
}

static void test_size_check(void) {
    uint32_t w, h, cb[6] = {1920, 2160, 1440, 1620, 3840, 2160},
             full[6] = {2560, 1440, 2560, 1440, 2560, 1440};
    fresh_game();
    CHECK(patch_check_size(1, BASE, &RES_MODES[0], &w, &h) == 0);
    memcpy(at(SIZES_RVA), cb, 24);
    CHECK(patch_check_size(1, BASE, &RES_MODES[RES_1620P_CB], &w, &h) == 1 && w == 1440);
    CHECK(patch_check_size(1, BASE, &RES_MODES[RES_1440P], &w, &h) == -1);
    memcpy(at(SIZES_RVA), full, 24);
    CHECK(patch_check_size(1, BASE, &RES_MODES[RES_1440P], &w, &h) == 1);
}

static void test_gate(void) {
    uint8_t d[2][0x78];
    struct gate g;
    int (*state)(int, uint8_t *), (*many)(int, uint8_t *, int);
    fresh_game();
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_1620P_CB]) == P_ON); /* they coexist */
    CHECK(!gate_install(&g, 1, BASE));
    /* call through the game's import table, as the game does */
    state = *(int (**)(int, uint8_t *))(GOT + (8 - 3) * 8);
    many = *(int (**)(int, uint8_t *, int))(GOT + (8 + 40) * 8);
    CHECK((uint64_t)state == g.ctl + GATE_READ_STATE && (uint64_t)many == g.ctl + GATE_READ);
    CHECK(*(uint64_t *)(GOT + 64) == (uint64_t)fake_set_rate);

    memset(g_pad_in, 0x33, sizeof(g_pad_in));
    *(uint32_t *)g_pad_in[0] = BTN_CROSS | BTN_R1;
    *(uint32_t *)g_pad_in[1] = BTN_CROSS | BTN_R1 | BTN_TOUCH;
    CHECK(state(0, d[0]) == 0 && !memcmp(d[0], g_pad_in[0], 0x78)); /* untouched */
    CHECK(many(0, d[0], 2) == 2 && rd(d[0]) == (BTN_CROSS | BTN_R1));
    CHECK(rd(d[1]) == BTN_CROSS); /* the shortcut never reaches the game */

    CHECK(!gate_block(&g, 1) && many(0, d[0], 2) == 2);
    for (int i = 0; i < 2; i++)
        CHECK(!rd(d[i]) && d[i][4] == 0x80 && d[i][7] == 0x80 && !d[i][8] && !d[i][9] &&
              !d[i][0x34] && d[i][0x4c] == 0x33);
    CHECK(!gate_block(&g, 0) && !state(0, d[0]) && !memcmp(d[0], g_pad_in[0], 0x78));

    /* the 120 Hz fix runs in the game, on request only */
    CHECK(g_rate == -1);
    ((struct gate_ctl *)g.ctl)->vblanks = 2;
    state(0, d[0]);
    CHECK(g_rate == 1 && g_handle == 77);
    g_rate = -1;
    CHECK(!gate_hold(&g, 2));
    state(0, d[0]);
    CHECK(g_rate == -1);

    fresh_game(); /* no controller import: nothing is written */
    g_no_pad = 1;
    CHECK(gate_install(&g, 1, BASE) && !g.ctl && g_writes == 0 && gate_block(&g, 1) == -1);
    fresh_game();
    *at(0x754b010) = 1;
    CHECK(gate_install(&g, 1, BASE) && g_writes == 0);
}

static void test_120hz(void) {
    uint64_t *slot = (uint64_t *)(GOT + (5 + 8) * 8);
    int (*open_)(int, int, int, const void *), (*buffers)(int, int, const void *, int, const void *);
    int lazy;
    for (lazy = 0; lazy < 2; lazy++) {
        fresh_game();
        CHECK(patch_resolution(1, BASE, &RES_MODES[RES_1620P_CB]) == P_ON); /* they coexist */
        if (lazy) /* not used yet: the slots lead back to their stubs */
            for (int i = 0; i < 2; i++)
                slot[i] = PLT + (uint64_t)(5 + i) * 16 + 6;
        CHECK(hz_install(1, BASE) == 2);
        open_ = (int (*)(int, int, int, const void *))slot[0];
        buffers = (int (*)(int, int, const void *, int, const void *))slot[1];
        g_asked = g_mode = 0;
        CHECK(open_(1, 2, 3, &g_handle) == 5 && g_asked == 5 && g_mode == 15);
        g_asked = 0;
        CHECK(buffers(5, 1, &g_handle, 3, &g_rate) == 44 && g_asked == 5);
        g_asked = g_has_120 = 0; /* the TV can't: the game goes on as it was */
        CHECK(open_(1, 2, 3, &g_handle) == 5 && buffers(5, 1, &g_handle, 3, &g_rate) == 44);
        g_has_120 = 1;
        g_open_ret = -3; /* an error is passed on */
        CHECK(open_(1, 2, 3, &g_handle) == -3 && !g_asked);
        g_open_ret = 5;
        CHECK(hz_install(1, BASE) == 2); /* twice is the same */
        struct gate g;
        CHECK(!gate_install(&g, 1, BASE) && slot[0] == BASE + 0x754b400 + HZ_OPEN);
    }
    fresh_game(); /* someone else's hook, or not linked yet: left alone */
    slot[0] = slot[1] = 0x1234567;
    CHECK(hz_install(1, BASE) == 0 && slot[0] == 0x1234567);
    fresh_game();
    *at(0x754b410) = 1;
    CHECK(hz_install(1, BASE) == -1 && g_writes == 0);
}

static void test_120fps(void) {
    static uint8_t before[217][11];
    int i;
    fresh_game();
    CHECK(patch_120(1, BASE) == P_ON);
    for (i = g_yields = 0; i < 217; i++) {
        run(SLEEP_SITES[i], SLEEP_SITES[i] + 10, NULL);
        CHECK(g_yields == i + 1);
    }
    CHECK(!memcmp(at(0x53ebd10), "\x41\xb9\0\0\0\0\x5a", 7));
    i = g_writes;
    CHECK(patch_120(1, BASE) == P_ALREADY && g_writes == i);

    fresh_game(); /* one that looks different is still replaced */
    *at(SLEEP_SITES[9]) = 0xbe;
    CHECK(patch_120(1, BASE) == P_ON && *at(SLEEP_SITES[9]) == 0xe8);
    fresh_game(); /* most of them: not this code */
    for (i = 0; i < 150; i++)
        *at(SLEEP_SITES[i]) = 0xbe;
    CHECK(patch_120(1, BASE) == P_MISMATCH && g_writes == 0);
    fresh_game(); /* still loading */
    memset(at(SLEEP_SITES[200]), 0, 10);
    CHECK(patch_120(1, BASE) == P_UNREADABLE && g_writes == 0);
    fresh_game(); /* another tool did a part */
    CHECK(patch_120(1, BASE) == P_ON);
    memcpy(at(SLEEP_SITES[3]), "\xbf\x10\x27\0\0\xe8\1\2\3\4", 10);
    CHECK(patch_120(1, BASE) == P_MISMATCH);

    for (int fail = 0; fail < 219; fail += 73) { /* a failed write undoes all of it */
        fresh_game();
        for (i = 0; i < 217; i++)
            memcpy(before[i], at(SLEEP_SITES[i]), 11);
        g_fail_after = fail;
        CHECK(patch_120(1, BASE) == P_FAILED);
        for (i = 0; i < 217; i++)
            CHECK(!memcmp(before[i], at(SLEEP_SITES[i]), 11));
        CHECK(at(0x53ebd10)[2] == 1 && at(0x5453102)[2] == 1);
    }
}

/* ---- a small SceShellCore: two functions read ATTRIBUTE3, one keeps it ---- */
static uint8_t *g_sc;
static int g_attached, g_sc_writes, g_sc_fail = -1;
int proc_pid(const char *n) { CHECK(!strcmp(n, "SceShellCore")); return 42; }
intptr_t kernel_dynlib_mapbase_addr(pid_t p, uint32_t h) { CHECK(p == 42 && !h); return (intptr_t)g_sc; }
int kernel_proc_copyout(pid_t p, intptr_t a, void *b, size_t n) {
    CHECK(p == 42 && a >= (intptr_t)g_sc && a + (intptr_t)n <= (intptr_t)g_sc + 0x14000);
    memcpy(b, (void *)a, n);
    return 0;
}
/* the code is execute-only, as on the PS5: a debugger's read or write fails
 * until it has been made accessible */
static int g_sc_prot = PROT_EXEC;
int kernel_get_vmem_protection(pid_t p, intptr_t a, size_t n) { (void)p; (void)a; (void)n; return g_sc_prot; }
int kernel_mprotect(pid_t p, intptr_t a, size_t n, int prot) { (void)p; (void)n; CHECK(!(a & 0x3fff)); g_sc_prot = prot; return 0; }
uint32_t kernel_get_fw_version(void) { return 0x12700000; }
int pt_attach(pid_t p) { (void)p; g_attached++; return 0; }
int pt_detach(pid_t p, int s) { (void)p; (void)s; g_attached--; return 0; }
int pt_copyin(pid_t p, const void *b, intptr_t a, size_t n) {
    (void)p;
    CHECK(g_attached == 1);
    if (!(g_sc_prot & PROT_WRITE) || g_sc_writes++ == g_sc_fail)
        return -1;
    memcpy((void *)a, b, n);
    return 0;
}
int pt_copyout(pid_t p, intptr_t a, void *b, size_t n) {
    (void)p;
    CHECK(g_attached == 1);
    if (!(g_sc_prot & PROT_READ))
        return -1;
    memcpy(b, (void *)a, n);
    return 0;
}

static void put_rel32(uint32_t from, uint32_t target) {
    const int32_t rel = (int32_t)(target - from - 4);
    memcpy(g_sc + from, &rel, 4);
}

static void fresh_shellcore(void) {
    static const uint8_t keeps[] = "\x55\x48\x89\xe5\x51\x50\x31\xd2\x48\x8d\x35____\xe8____"
                                   "\x59\x59\x89\x81\x34\x02\0\0\x31\xc0\x5d\xc3";
    static const uint8_t reads[] = "\x55\x48\x89\xe5\x31\xc9\x48\x8d\x35____\xe8____"
                                   "\x31\xc0\x5d\xc3";
    static const uint8_t get[] = "\xb8\0\1\0\0\xc3"; /* mov eax, 0x100; ret */
    uint8_t self[96] = {0x4f, 0x15, 0x3d, 0x1d};
    Elf64_Ehdr eh = {.e_ident = {0x7f, 'E', 'L', 'F'}, .e_phnum = 2};
    Elf64_Phdr ph[2] = {{.p_type = PT_LOAD, .p_flags = PF_R | PF_X, .p_filesz = 0x8e00, .p_memsz = 0x8e00},
                        {.p_type = PT_LOAD, .p_flags = PF_R, .p_vaddr = 0x10000, .p_filesz = 0x1000, .p_memsz = 0x1000}};
    FILE *f = fopen(SHELLCORE_ELF, "w");
    CHECK(f);
    self[24] = 2;
    fwrite(self, sizeof(self), 1, f);
    fwrite(&eh, sizeof(eh), 1, f);
    fwrite(ph, sizeof(ph), 1, f);
    fclose(f);
    if (g_sc)
        munmap(g_sc, 0x14000);
    g_sc = mmap(NULL, 0x14000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(g_sc != MAP_FAILED);
    memcpy(g_sc + 0x10100, "\0ATTRIBUTE3", 12);
    memcpy(g_sc + 0x1000, keeps, sizeof(keeps) - 1);
    put_rel32(0x100b, 0x10101);
    put_rel32(0x1010, 0x3000);
    memcpy(g_sc + 0x1100, reads, sizeof(reads) - 1);
    put_rel32(0x1109, 0x10101);
    put_rel32(0x110e, 0x3000);
    memcpy(g_sc + 0x3000, get, sizeof(get) - 1);
    g_sc[0x2000] = g_sc[0x2010] = 0xe8;
    put_rel32(0x2001, 0x1000);
    put_rel32(0x2011, 0x1100);
    g_sc[0x2005] = g_sc[0x2015] = 0xc3;
    g_attached = g_sc_writes = 0;
    g_sc_fail = -1;
}

/* the info's ATTRIBUTE3 after the call at `site` */
static uint32_t attribute(uint32_t site, const char *title) {
    uint8_t info[0x400] = {0};
    void *rcx = site == 0x2000 ? info : NULL, *rdx = site == 0x2000 ? NULL : info;
    CHECK(!((int (*)(const char *, void *, void *, void *))(void *)(g_sc + site))(title, NULL, rdx, rcx));
    return rd(info + 0x234);
}

static void test_shellcore(void) {
    static uint8_t clean[0x14000];
    fresh_shellcore();
    memcpy(clean, g_sc, sizeof(clean));
    CHECK(attribute(0x2000, "CUSA03041") == 0x100);
    CHECK(!shellcore_allow_120() && !g_attached && g_sc_prot == PROT_EXEC);
    CHECK(attribute(0x2000, "CUSA03041") == 0x40140 && attribute(0x2010, "CUSA03041") == 0x40040);
    CHECK(attribute(0x2000, "CUSA08519") == 0x40140 && attribute(0x2000, "CUSA15698") == 0x40140);
    CHECK(attribute(0x2000, "EP1004-CUSA08568_00-RDR2") == 0x40140);
    CHECK(attribute(0x2000, "CUSA03042") == 0x100 && attribute(0x2000, "PPSA03041") == 0x100);
    CHECK(attribute(0x2000, "") == 0x100 && attribute(0x2000, "NPXS40000") == 0x100);
    int n = g_sc_writes;
    CHECK(!shellcore_allow_120() && g_sc_writes == n); /* once per console start */

    for (int fail = 0; fail < 3; fail++) { /* a failed write leaves the calls alone */
        fresh_shellcore();
        g_sc_fail = fail;
        CHECK(shellcore_allow_120() == -1 && !g_attached && !memcmp(clean, g_sc, 0x8e00));
        CHECK(attribute(0x2000, "CUSA03041") == 0x100 && g_sc_prot == PROT_EXEC);
        /* the next try does all of it: 0.2.1 took its own leftovers for done */
        CHECK(!shellcore_allow_120() && attribute(0x2000, "CUSA03041") == 0x40140 &&
              attribute(0x2010, "CUSA03041") == 0x40040);
    }
    fresh_shellcore(); /* another tool's block */
    g_sc[0xc000 - 1] = 1;
    CHECK(shellcore_allow_120() == -1 && !g_sc_writes);
    fresh_shellcore(); /* another firmware's code */
    g_sc[0x1006] = 0x90;
    CHECK(shellcore_allow_120() == -1 && !g_sc_writes);
    unlink(SHELLCORE_ELF);
}

static void test_frames(void) {
    struct frames f;
    struct stats v;
    uint64_t now = 5000000;
    int i;
    memset(&f, 0, sizeof(f));
    frames_view(&f, now, &v);
    CHECK(v.fps == -1 && v.low1 == -1 && v.ft_x10 == -1);
    for (i = 0; i < 700; i++, now += 16667) /* 60 fps, measured a little off */
        frames_add(&f, now + (uint64_t)(i % 3) * 100, 1), frames_view(&f, now + 200, &v);
    CHECK(v.fps == 60 && v.ft_x10 == 167 && v.low1 >= 59 && v.low1 <= 60);
    CHECK(v.bar[0] >= 82 && v.bar[VU_BARS - 1] <= 85); /* 16.7 ms */
    for (i = 0; i < 600; i++) { /* a 50 ms hitch every second or so */
        now += i % 60 ? 16667 : 50000;
        frames_add(&f, now, 1);
        frames_view(&f, now, &v);
    }
    CHECK(v.low1 == 20 && v.fps >= 56 && v.fps <= 60);
    for (i = 0; i < VU_BARS && v.bar[i] != VU_BAR_MAX; i++)
        ;
    CHECK(i < VU_BARS);
    frames_view(&f, now + 3000000, &v); /* a loading screen */
    CHECK(v.fps == 0 && v.bar[VU_BARS - 1] == VU_BAR_MAX);
    memset(&f, 0, sizeof(f));
    for (i = 0; i < 3000; i++, now += 16667) /* two at a time: 120 fps */
        frames_add(&f, now, 2);
    frames_view(&f, now, &v);
    CHECK(v.fps == 120 && v.ft_x10 == 83 && v.low1 == 120);
}

static void test_settings(void) {
    char dir[] = "/tmp/vu-XXXXXX", path[64];
    struct settings s, t;
    CHECK(mkdtemp(dir));
    snprintf(path, sizeof(path), "%s/settings.txt", dir);
    CHECK(settings_load(&s, path) == -1 && s.fps == 60 && s.res == RES_4K_CB && !s.safe && !s.stats);
    s = (struct settings){120, RES_1440P, 1, SAFE_FPS_ONLY, 1, 1, 1};
    CHECK(!settings_save(&s, path) && !settings_load(&t, path) && !memcmp(&s, &t, sizeof(s)));
    FILE *f = fopen(path, "w"); /* edited by hand, badly */
    fputs("fps=144\r\nresolution=8k\nsafe_mode=9\nnonsense\n=\nresolution=1080p\r\n", f);
    fclose(f);
    CHECK(!settings_load(&t, path) && t.fps == 60 && t.res == RES_1080P && !t.safe);
    f = fopen(path, "w"); /* 0.1.0's file */
    fputs("fps60=0\nresolution=1440p\n", f);
    fclose(f);
    CHECK(!settings_load(&t, path) && !t.fps && t.res == RES_1440P);
    unlink(path);
    rmdir(dir);

    settings_default(&s);
    CHECK(!guard_failed(&s) && !s.safe); /* nothing pending: a normal close */
    s.pending = 1;
    CHECK(guard_failed(&s) && s.safe == SAFE_FPS_ONLY && !s.pending);
    s.pending = 1;
    CHECK(guard_failed(&s) && s.safe == SAFE_NOTHING);
    s.pending = 1;
    CHECK(!guard_failed(&s) && s.safe == SAFE_NOTHING && !s.pending);
    settings_default(&s);
    s.res = RES_DEFAULT; /* 120 falls back to 60 */
    s.fps = 120;
    s.pending = 1;
    CHECK(guard_failed(&s) && s.safe == SAFE_FPS_ONLY);
    settings_default(&s);
    s.res = RES_DEFAULT; /* 60 FPS was all there was */
    s.pending = 1;
    CHECK(guard_failed(&s) && s.safe == SAFE_NOTHING);
}

static void test_menu(void) {
    struct menu m = {0};
    struct settings s;
    struct status st = {0};
    struct vu_screen o;
    settings_default(&s);
    CHECK(!menu_input(&m, BTN_CROSS, &s) && !m.open);
    menu_input(&m, BTN_L1 | BTN_R1 | BTN_TOUCH, &s); /* another tool's */
    CHECK(!m.open);
    menu_input(&m, 0, &s);
    menu_input(&m, BTN_R1, &s);
    menu_input(&m, BTN_R1 | BTN_TOUCH, &s);
    CHECK(m.open && menu_blocks_game(&m));
    menu_input(&m, BTN_R1 | BTN_TOUCH, &s); /* held: stays open */
    CHECK(m.open);
    menu_input(&m, 0, &s);
    menu_input(&m, BTN_DOWN, &s);
    CHECK(menu_input(&m, BTN_DOWN | BTN_RIGHT, &s) && s.res == RES_1440P);
    CHECK(!menu_input(&m, BTN_RIGHT, &s)); /* no repeat while held */
    menu_input(&m, 0, &s);
    CHECK(menu_input(&m, BTN_LEFT, &s) && s.res == RES_4K_CB);
    menu_input(&m, 0, &s);
    CHECK(menu_input(&m, BTN_LEFT, &s) && s.res == RES_DEFAULT); /* wraps */

    st.launched = 1;
    settings_default(&st.active);
    st.fps = 60;
    menu_render(&m, &s, &st, NULL, &o);
    CHECK(o.menu && !o.stats && o.row == 1 && !strcmp(o.menu_text[1].s, "60 FPS"));
    CHECK(!strcmp(o.menu_text[4].s, "RESOLUTION") && !strcmp(o.menu_text[5].s, "GAME DEFAULT"));
    CHECK(strstr(o.menu_text[VU_MENU_TEXTS - 1].s, "Restart"));
    s = st.active;
    s.stats = 1; /* takes effect at once */
    menu_render(&m, &s, &st, NULL, &o);
    CHECK(!o.menu_text[VU_MENU_TEXTS - 1].s[0]);

    /* every text fits its card: DejaVu Sans Bold's widths, FloridaPerf's font */
    for (m.row = 0; m.row < VU_MENU_ROWS; m.row++)
        for (int r = 0; r < RES_COUNT; r++)
            for (int f = 0; f <= 120; f += 60) {
                s.res = r;
                s.fps = f;
                s.safe = r % SAFE_COUNT;
                menu_render(&m, &s, &st, NULL, &o);
                for (int i = 0; i < VU_MENU_TEXTS; i++)
                    CHECK(strlen(o.menu_text[i].s) * o.menu_text[i].size * 0.52 <= 656);
                for (int i = 2; i < 10; i += 2)
                    CHECK((strlen(o.menu_text[i].s) + strlen(o.menu_text[i + 1].s)) * 30 * 0.75 < 656);
            }
    m.row = 0;
    s = st.active;
    menu_input(&m, 0, &s);
    CHECK(menu_input(&m, BTN_RIGHT, &s) && s.fps == 120);
    menu_render(&m, &s, &st, NULL, &o);
    CHECK(!strcmp(o.menu_text[3].s, "120 HZ"));
    menu_input(&m, 0, &s);
    CHECK(menu_input(&m, BTN_RIGHT, &s) && s.fps == 0);
    menu_input(&m, 0, &s);
    CHECK(menu_input(&m, BTN_LEFT, &s) && s.fps == 120);

    struct stats v = {120, 98, 83, 54, 65, 70, 2230, 40, 192, 13400, {7}};
    st.w = 1920;
    st.h = 2160;
    menu_render(&m, &s, &st, &v, &o);
    CHECK(o.stats && o.bar[0] == 7 && !strcmp(o.stats_text[2].s, "2160P CB"));
    CHECK(!strcmp(o.stats_text[4].s, "120") && !strcmp(o.stats_text[8].s, "8.3MS"));
    CHECK(!strcmp(o.stats_text[13].s, "2.23GHZ") && !strcmp(o.stats_text[16].s, "13.0/16G"));
    CHECK(!strcmp(o.stats_text[19].s, "FAN 40%"));
    memset(&v, 0xff, sizeof(v)); /* nothing is known */
    st.w = st.h = 0;
    menu_render(&m, &s, &st, &v, &o);
    CHECK(!strcmp(o.stats_text[4].s, "--") && !o.stats_text[2].s[0] && !o.stats_text[19].s[0]);

    menu_input(&m, 0, &s);
    menu_input(&m, BTN_CIRCLE, &s);
    CHECK(!m.open && menu_blocks_game(&m)); /* the game doesn't get this press */
    menu_input(&m, 0, &s);
    CHECK(!menu_blocks_game(&m));
}

int main(void) {
    test_fps();
    test_resolution();
    test_size_check();
    test_gate();
    test_120hz();
    test_120fps();
    test_shellcore();
    test_frames();
    test_settings();
    test_menu();
    puts("all tests passed");
    return 0;
}
