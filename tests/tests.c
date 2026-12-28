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
#include "script_ctl.h"
#include "sites120.h"
#include "trigger_data.h"
#include "vu.h"

/* the clean code, as the game has it: the tests need the same tables */
#include "../src/patch.c"
#include "../src/script.c"

#define BASE 0x400000ull
#define SPAN 0x9738000ull
#define PLT 0x6f5dd60ull  /* where the published call bytes point */
#define GOT 0x6f70000ull
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __func__, __LINE__, #c); exit(1); } } while (0)

static uint8_t *at(uint64_t rva) { return (uint8_t *)(BASE + rva); }

/* ---- the console, faked ---- */
static int g_writes, g_fail_after = -1, g_no_pad;
static int g_half; /* a failed write leaves half of it */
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
        if (g_half)
            memcpy((void *)a, d, len / 2);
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
static uint64_t g_now;
uint64_t now_us(void) { return g_now; }

/* the DualSense: the last effect it was sent */
static struct { uint8_t mask, pad[7]; struct { uint32_t mode, pad; uint8_t p[48]; } c[2]; } g_fx;
static int g_sent, g_fx_rc, g_pad_ret;
static const char *g_no_sym;
static uint64_t fake_time(void) { return g_now; }
static int fake_user(int *id) { *id = 7; return 0; }
static int fake_pad_handle(int user, int type, int i) { CHECK(user == 7 && !type && !i); return g_pad_ret; }
static int fake_effect(int h, const void *fx) {
    CHECK(h == g_pad_ret && sizeof(g_fx) == 120);
    memcpy(&g_fx, fx, sizeof(g_fx));
    g_sent++;
    return g_fx_rc;
}

uint64_t proc_sym(uint32_t pid, const char *lib, const char *name) {
    (void)pid;
    if (!strcmp(lib, "libSceVideoOut.sprx"))
        return !strcmp(name, "sceVideoOutOpen")               ? (uint64_t)fake_open
               : !strcmp(name, "sceVideoOutRegisterBuffers")   ? (uint64_t)fake_buffers
               : !strcmp(name, "sceVideoOutIsOutputSupported") ? (uint64_t)fake_supported
               : !strcmp(name, "sceVideoOutConfigureOutput")   ? (uint64_t)fake_configure : 0;
    if (g_no_sym && !strcmp(name, g_no_sym))
        return 0;
    if (!strcmp(lib, "libkernel.sprx"))
        return !strcmp(name, "sceKernelGetProcessTime") ? (uint64_t)fake_time : 0;
    if (!strcmp(lib, "libSceUserService.sprx"))
        return !strcmp(name, "sceUserServiceGetInitialUser") ? (uint64_t)fake_user : 0;
    CHECK(!strcmp(lib, "libScePad.sprx"));
    if (g_no_pad)
        return 0;
    return !strcmp(name, "scePadReadState")          ? (uint64_t)fake_read_state
           : !strcmp(name, "scePadRead")             ? (uint64_t)fake_read
           : !strcmp(name, "scePadGetHandle")        ? (uint64_t)fake_pad_handle
           : !strcmp(name, "scePadSetTriggerEffect") ? (uint64_t)fake_effect : 0;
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
    g_no_pad = g_half = 0;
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
    uint64_t base = 0;
    int r;
    fresh_game();
    CHECK(!patch_find_base(1, &base) && base == BASE);
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_1080P]) == P_ON);
    CHECK(!patch_find_base(1, &base) && base == BASE); /* patched already */
    at(SIZE_RVA)[-1] ^= 1;
    CHECK(patch_find_base(1, &base) == -1); /* another version */
    for (r = 0; r < RES_DEFAULT; r++) {
        const struct res_mode *m = &RES_MODES[r];
        fresh_game();
        CHECK(patch_resolution(1, BASE, m) == P_ON);
        CHECK(at(SNAP_RVA)[0] == 0xeb);
        /* caves are written before anything jumps to them */
        CHECK(g_log[0].addr == BASE + SIZE_CAVE);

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
        }
    }

    /* twice is the same as once; another mode needs a restart */
    fresh_game();
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_4K_CB]) == P_ON);
    r = g_writes;
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_4K_CB]) == P_ALREADY);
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
    for (r = 0; r < 3; r++) {
        fresh_game();
        g_fail_after = r;
        CHECK(patch_resolution(1, BASE, &RES_MODES[RES_4K_CB]) == P_FAILED);
        CHECK(!memcmp(at(SNAP_RVA - 32), SNAP_CTX, 64));
        CHECK(!memcmp(at(SIZE_RVA - 32), SIZE_CTX, 64));
    }
}

static void test_size_check(void) {
    uint32_t w, h, cb[6] = {1920, 2160, 1920, 2160, 3840, 2160},
             full[6] = {1920, 1080, 1920, 1080, 1920, 1080};
    fresh_game();
    CHECK(patch_check_size(1, BASE, &RES_MODES[0], &w, &h) == 0);
    memcpy(at(SIZES_RVA), cb, 24);
    CHECK(patch_check_size(1, BASE, &RES_MODES[RES_4K_CB], &w, &h) == 1 && w == 1920 && h == 2160);
    CHECK(patch_check_size(1, BASE, &RES_MODES[RES_1080P], &w, &h) == -1);
    memcpy(at(SIZES_RVA), full, 24);
    CHECK(patch_check_size(1, BASE, &RES_MODES[RES_1080P], &w, &h) == 1);
}

static void test_gate(void) {
    uint8_t d[2][0x78];
    struct gate g;
    int (*state)(int, uint8_t *), (*many)(int, uint8_t *, int);
    fresh_game();
    CHECK(patch_resolution(1, BASE, &RES_MODES[RES_4K_CB]) == P_ON); /* they coexist */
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
        CHECK(patch_resolution(1, BASE, &RES_MODES[RES_4K_CB]) == P_ON); /* they coexist */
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
/* ---- the game's script functions: the call is where 1.32 has it, the rest is
 * just enough to run ---- */
#define CATTLEMAN 0x169f59f7u
#define STORY 0x9500000u /* the scripts' shared numbers: 8 bytes each */
static int g_ped, g_online;
static uint32_t *story(int i) { return (uint32_t *)at(STORY + (uint32_t)i * 8); }
static int fake_player(void *info) { return info == &g_ped ? g_ped : -1; }
struct native { int *ret; uint32_t argc, pad; const void *args; };
static void fake_online(struct native *c) { *c->ret = g_online; }

/* what the triggers ask the game */
static struct { uint32_t weapon; int rounds, shooting, ready, control, paused, faded, loading; } g_hand;
static const uint64_t *args(const struct native *c, uint32_t n) { CHECK(c->argc == n); return c->args; }
static void fake_player_id(struct native *c) { args(c, 0); *c->ret = 3; }
static void fake_control(struct native *c) { CHECK(args(c, 1)[0] == 3); *c->ret = g_hand.control; }
static void fake_paused(struct native *c) { args(c, 0); *c->ret = g_hand.paused; }
static void fake_faded(struct native *c) { args(c, 0); *c->ret = g_hand.faded; }
static void fake_loading(struct native *c) { args(c, 0); *c->ret = g_hand.loading; }
static int g_looked;
static void fake_weapon(struct native *c) {
    const uint64_t *a = args(c, 5);
    g_looked++;
    CHECK(a[0] == (uint64_t)g_ped && a[2] == 1 && !a[3] && !a[4]);
    *(uint32_t *)a[1] = g_hand.weapon;
    *c->ret = g_hand.weapon != 0;
}
static void fake_ammo(struct native *c) {
    const uint64_t *a = args(c, 3);
    CHECK(a[0] == (uint64_t)g_ped && a[2] == g_hand.weapon);
    *(int *)a[1] = g_hand.rounds;
    *c->ret = g_hand.rounds >= 0;
}
static void fake_shooting(struct native *c) { CHECK(args(c, 1)[0] == (uint64_t)g_ped); *c->ret = g_hand.shooting; }
static void fake_ready(struct native *c) { CHECK(args(c, 1)[0] == (uint64_t)g_ped); *c->ret = g_hand.ready; }
static void (*const FAKE_NATIVE[N_COUNT])(struct native *) = {
    [N_PLAYER_ID] = fake_player_id, [N_CONTROL] = fake_control, [N_PAUSED] = fake_paused,
    [N_FADED] = fake_faded,         [N_LOADING] = fake_loading, [N_WEAPON] = fake_weapon,
    [N_AMMO] = fake_ammo,           [N_SHOOTING] = fake_shooting, [N_READY] = fake_ready};

static void jump_to(uint64_t rva, uint64_t fn) { /* mov rax, fn; jmp rax */
    memcpy(at(rva), "\x48\xb8", 2);
    memcpy(at(rva + 2), &fn, 8);
    memcpy(at(rva + 10), "\xff\xe0", 2);
}

/* the game lists its script functions: mov rcx, hash; lea rdx, [function]. For some
 * it is mov r13, hash; ...; lea rcx, [function] */
static uint32_t list_at(int i) { return 0x1d0fff0 + (uint32_t)i * 0x40; } /* one across two reads */
static void list_native(int i, uint32_t rva) {
    const int other = i == N_AMMO, lea = other ? 30 : 10;
    const int32_t rel = (int32_t)(rva - (list_at(i) + (uint32_t)lea + 7));
    memcpy(at(list_at(i)), other ? "\x49\xbd" : "\x48\xb9", 2);
    memcpy(at(list_at(i) + 2), &NATIVES[i].hash, 8);
    memcpy(at(list_at(i) + (uint32_t)lea), other ? "\x48\x8d\x0d" : "\x48\x8d\x15", 3);
    memcpy(at(list_at(i) + (uint32_t)lea + 3), &rel, 4);
}

static void script_game(void) {
    const uint64_t info = (uint64_t)&g_ped;
    const int32_t rel = 0x5f02a80 - (CALL_RVA + 5);
    size_t i;
    fresh_game();
    memcpy(at(PLAYER_RVA), "\x53\x48\x89\xfb\x48\xbf", 6); /* push rbx; mov rbx,rdi; mov rdi,info */
    memcpy(at(PLAYER_RVA + 6), &info, 8);
    memset(at(PLAYER_RVA + 14), 0x90, CALL_RVA - PLAYER_RVA - 14);
    *at(CALL_RVA) = 0xe8;
    memcpy(at(CALL_RVA + 1), &rel, 4);
    memcpy(at(CALL_RVA + 5), "\x48\x8b\x0b\x89\x01\x5b\xc3", 7); /* *ret = eax */
    jump_to(0x5f02a80, (uint64_t)fake_player);
    jump_to(ONLINE_RVA, (uint64_t)fake_online);
    for (i = 0; i < N_COUNT; i++) {
        jump_to(NATIVES[i].rva, (uint64_t)FAKE_NATIVE[i]);
        list_native((int)i, NATIVES[i].rva);
    }
    g_hand = (typeof(g_hand)){.weapon = CATTLEMAN, .rounds = 6, .ready = 1, .control = 1};
    g_no_sym = NULL;
    g_sent = g_fx_rc = 0;
    g_pad_ret = 0; /* a handle can be 0 */
    memset(&g_fx, 0, sizeof(g_fx));
    memset(g_pad_in, 0, sizeof(g_pad_in));
    for (i = 0; i < KNOWN_COUNT; i++)
        KNOWN[i].sum = sum32(at(KNOWN[i].rva), KNOWN[i].len);
    *(uint32_t *)at(FRAME_RVA) = 1000;
    *(int *)at(SAVE_STATE_RVA) = 0;
    *at(MISSION_RVA) = 0;
    g_ped = 1234;
    g_online = 0;
    *(uint64_t *)at(STORY_RVA) = BASE + STORY;
    *at(STORY_LOADED_RVA) = 1;
    *story(2) = 4; /* the game has autosaved before */
    *story(6) = 777000;
    *story(79) = 0x0d7114c9; /* Arthur */
    g_now = 1000000;
}

static int player_ped(void) { /* the game's scripts ask who the player is */
    int out = 0;
    struct native c = {&out, 0, 0, NULL};
    ((void (*)(struct native *))at(PLAYER_RVA))(&c);
    return out;
}

static void test_script(void) {
    struct script x;
    uint8_t before[8];
    uint32_t i;

    script_game();
    CHECK(player_ped() == 1234); /* the fake itself */
    CHECK(!script_install(&x, 1, BASE) && player_ped() == 1234);
    g_ped = 0;
    CHECK(player_ped() == 0);

    /* one other byte in any of the functions: nothing is written */
    for (i = 0; i < KNOWN_COUNT; i++) {
        script_game();
        *at(KNOWN[i].rva + KNOWN[i].len - 1) ^= 1;
        CHECK(script_install(&x, 1, BASE) == -1 && !x.ctl && !g_writes);
    }
    script_game(); /* someone else's code where ours goes */
    *at(SCRIPT_BLOB_RVA + 5) = 1;
    CHECK(script_install(&x, 1, BASE) == -1 && !x.ctl && !g_writes);
    script_game(); /* the call can't be changed: the game stays as it was */
    memcpy(before, at(CALL_RVA), 8);
    g_fail_after = g_half = 1;
    CHECK(script_install(&x, 1, BASE) == -1 && !x.ctl && !memcmp(before, at(CALL_RVA), 8));
    CHECK(player_ped() == 1234);
    CHECK(script_save(&x) == SAVE_FAILED); /* not installed */

    script_game(); /* the clock is read from outside */
    *(int *)at(HOURS_RVA) = 14;
    *(int *)at(HOURS_RVA + 4) = 5;
    CHECK(script_clock(1, BASE) == 14 * 60 + 5 && !g_writes);
    *(int *)at(HOURS_RVA + 4) = 60;
    CHECK(script_clock(1, BASE) == -1 && script_clock(1, 0) == -1);
}

/* asks for a save and lets the frame come in which the game's script is told */
static enum save_state ask_save(struct script *x) {
    const enum save_state st = script_save(x);
    CHECK(st == SAVE_WAIT && player_ped() == 1234 && *story(2) == 4);
    CHECK(script_save_poll(x, st) == SAVE_WAIT); /* not yet */
    *(uint32_t *)at(FRAME_RVA) += SAVE_DELAY;
    CHECK(player_ped() == 1234 && player_ped() == 1234 && *story(2) == 5);
    CHECK(script_save_poll(x, st) == SAVE_WAIT);
    return st;
}

static void test_save(void) {
    struct script x;
    enum save_state st;
    uint32_t before[128];
    script_game();
    CHECK(!script_install(&x, 1, BASE));
    memcpy(before, story(0), sizeof(before));
    st = ask_save(&x);
    before[4] = 5; /* one bit of one number is all that changed */
    CHECK(!memcmp(before, story(0), sizeof(before)));
    *story(2) = 6; /* the script has started: not asked again in the same frame */
    CHECK(player_ped() == 1234 && *story(2) == 6);
    CHECK((st = script_save_poll(&x, st)) == SAVE_BUSY && script_save_poll(&x, st) == SAVE_BUSY);
    *(uint32_t *)at(FRAME_RVA) += 100;
    *story(2) = 4;
    *story(6) = 780000; /* when it last saved */
    CHECK((st = script_save_poll(&x, st)) == SAVE_DONE && script_save_poll(&x, st) == SAVE_DONE);
    CHECK(player_ped() == 1234 && *story(2) == 4); /* once */

    st = ask_save(&x); /* the file couldn't be written */
    *story(2) = 4;
    *story(6) = 790000;
    *(int *)at(SAVE_STATE_RVA) = 2;
    *(uint32_t *)at(FRAME_RVA) += 5;
    CHECK(script_save_poll(&x, st) == SAVE_FAILED);
    *(int *)at(SAVE_STATE_RVA) = 0;

    st = ask_save(&x); /* the script says no: a cutscene, a shop */
    *story(2) = 0;
    *(uint32_t *)at(FRAME_RVA) += 5;
    CHECK(script_save_poll(&x, st) == SAVE_REFUSED);
    *story(2) = 4;

    st = ask_save(&x); /* it waits too long: taken back, or it would save out of the blue */
    *(uint32_t *)at(FRAME_RVA) += 5;
    g_now += 9000000;
    CHECK(script_save_poll(&x, st) == SAVE_WAIT);
    g_now += 2000000;
    CHECK(script_save_poll(&x, st) == SAVE_REFUSED && *story(2) == 4);
    st = script_save(&x); /* the same if the frame never comes */
    g_now += 11000000;
    CHECK(script_save_poll(&x, st) == SAVE_REFUSED);
    *(uint32_t *)at(FRAME_RVA) += SAVE_DELAY;
    CHECK(player_ped() == 1234 && *story(2) == 4);

    script_save(&x); /* online, or nobody there: nothing is asked */
    *(uint32_t *)at(FRAME_RVA) += SAVE_DELAY;
    g_online = 1;
    CHECK(player_ped() == 1234 && *story(2) == 4);
    g_online = g_ped = 0;
    CHECK(player_ped() == 0 && *story(2) == 4);
    g_ped = 1234;
    *at(MISSION_RVA) = 1;
    CHECK(script_save(&x) == SAVE_MISSION);
    *at(MISSION_RVA) = 0;

    *story(79) = 0x00b69710; /* John */
    CHECK(script_save(&x) == SAVE_WAIT);
    g_writes = 0; /* not the story's numbers: hands off */
    *story(79) = 0x1234;
    CHECK(script_save(&x) == SAVE_FAILED);
    *story(79) = 0x00b69710;
    *at(STORY_LOADED_RVA) = 0;
    CHECK(script_save(&x) == SAVE_FAILED);
    *at(STORY_LOADED_RVA) = 1;
    *(uint64_t *)at(STORY_RVA) = 0;
    CHECK(script_save(&x) == SAVE_FAILED && !g_writes);
}

/* ---- the triggers ---- */
enum { L2, R2 };
enum { FX_OFF, FX_VIBRATION = 3, FX_ZONES = 4 }; /* scePadSetTriggerEffect's */

/* one more frame, `ms` later; the game asks who the player is more than once in it.
 * Returns which triggers were sent something */
static int frame(int ms) {
    const int before = g_sent;
    g_now += (uint64_t)ms * 1000;
    *(uint32_t *)at(FRAME_RVA) += 1;
    g_fx.mask = 0;
    g_looked = 0;
    CHECK(player_ped() == g_ped && player_ped() == g_ped && g_sent <= before + 1);
    CHECK(g_looked <= 1);
    return g_sent > before ? g_fx.mask : 0;
}
static int is(int side, uint32_t mode, const uint8_t *p, size_t n) {
    return g_fx.c[side].mode == mode && !memcmp(g_fx.c[side].p, p, n);
}
static const struct gun *gun_of(uint32_t hash) {
    size_t i;
    for (i = 0; i < GUN_COUNT; i++)
        if (GUNS[i].hash == hash)
            return &GUNS[i];
    return NULL;
}
static void with_triggers(struct script *x) {
    script_game();
    CHECK(!script_install(x, 1, BASE) && x->state && !script_triggers(x, 1));
}

static void test_trigger_table(void) {
    size_t i, k;
    for (i = 0; i < GUN_COUNT; i++) {
        const struct gun *g = &GUNS[i];
        CHECK(gun_of(g->hash) == g); /* each only once */
        for (k = 0; k < 10; k++)
            CHECK(g->aim[k] <= 8 && g->pull[k] <= 8 && g->work[k] <= 8);
        for (k = 0; k < 7; k++)
            CHECK(g->kick[k] <= 8);
        CHECK(!g->kick[0] || (g->kick_ms && g->kick_hz));
        CHECK(g->kind != BOW || (g->slack && g->tense > g->slack && g->tense <= 8));
        CHECK(g->kind != ROPE || (g->slack && g->tense > g->slack && g->tense <= 8));
    }
}

static void test_triggers_install(void) {
    static const char *const syms[] = {"sceKernelGetProcessTime", "sceUserServiceGetInitialUser",
                                       "scePadGetHandle", "scePadSetTriggerEffect"};
    struct script x;
    int i;
    with_triggers(&x);
    CHECK(frame(16) == 3 && is(R2, FX_ZONES, gun_of(CATTLEMAN)->pull, 10));

    /* a function that isn't where 1.32 has it, or isn't listed: no triggers, but quicksave */
    for (i = 0; i < 2 * N_COUNT; i++) {
        script_game();
        if (i < N_COUNT)
            list_native(i, NATIVES[i].rva + 16);
        else
            memset(at(list_at(i - N_COUNT)), 0, 40);
        CHECK(!script_install(&x, 1, BASE) && x.ctl && !x.state && script_triggers(&x, 1));
        CHECK(!frame(16) && script_save(&x) == SAVE_WAIT);
    }
    for (i = 0; i < 4; i++) { /* the same without one of the system's functions */
        script_game();
        g_no_sym = syms[i];
        CHECK(!script_install(&x, 1, BASE) && x.ctl && !x.state && !frame(16));
    }
    script_game(); /* or if the game uses the memory */
    *at(STATE_RVA + sizeof(struct script_state) - 1) = 1;
    CHECK(!script_install(&x, 1, BASE) && !x.state && !frame(16));
}

static void test_triggers(void) {
    const struct gun *g = gun_of(CATTLEMAN);
    const uint8_t mush[10] = {0, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    int *const away[] = {&g_hand.paused, &g_hand.faded, &g_hand.loading, &g_online};
    struct script x;
    uint32_t used;
    int i;

    script_game(); /* off until asked for */
    CHECK(!script_install(&x, 1, BASE) && !frame(16) && !g_sent);
    CHECK(!script_triggers(&x, 1) && frame(16) == 3);
    CHECK(is(L2, FX_ZONES, g->aim, 10) && is(R2, FX_ZONES, g->pull, 10));
    CHECK(!frame(16)); /* nothing new: nothing sent */
    CHECK(frame(1100) == 3); /* once a second, for a controller that was switched off */

    /* the hammer has to be cocked first */
    g_hand.ready = 0;
    CHECK(frame(100) == 2 && is(R2, FX_ZONES, g->work, 10));
    g_hand.ready = 1;
    CHECK(!frame(16) && frame(50) == 2 && is(R2, FX_ZONES, g->pull, 10)); /* at most 20 a second */

    /* a shot: the kick starts at once, dies down and is over */
    g_hand.shooting = 1;
    g_hand.rounds = 5;
    CHECK(frame(1) == 2 && is(R2, FX_VIBRATION, (uint8_t[]){0, 8, 40}, 3));
    CHECK(!frame(1));
    CHECK(frame(16) == 2 && is(R2, FX_VIBRATION, (uint8_t[]){0, 7, 40}, 3));
    g_hand.shooting = 0;
    CHECK(frame(16) == 2 && is(R2, FX_VIBRATION, (uint8_t[]){0, 4, 40}, 3));
    CHECK(frame(16) == 2 && is(R2, FX_VIBRATION, (uint8_t[]){0, 2, 40}, 3));
    CHECK(frame(16) == 2 && is(R2, FX_ZONES, g->pull, 10));
    g_hand.shooting = 1; /* the next one while the game still calls the last one a shot */
    CHECK(frame(100) == 2 && frame(16) == 2 && g_fx.c[R2].p[1] == 7);
    g_hand.rounds = 4;
    CHECK(frame(5) == 2 && is(R2, FX_VIBRATION, (uint8_t[]){0, 8, 40}, 3));
    g_hand.shooting = 0;
    frame(500);
    g_hand.rounds = 6; /* reloading isn't shooting */
    CHECK(frame(100) != 2 || g_fx.c[R2].mode != FX_VIBRATION);

    /* empty: a hammer still falls, a pistol's slide is back */
    g_hand.rounds = 0;
    g_hand.ready = 0;
    frame(500);
    CHECK(frame(1100) == 3 && is(R2, FX_ZONES, g->pull, 10));
    g_hand.weapon = 0x657065d6; /* Semi-Automatic Pistol */
    CHECK(gun_of(g_hand.weapon)->dead && frame(100) == 2 && is(R2, FX_ZONES, mush, 10));
    g_hand.rounds = 8; /* nothing to cock on it */
    CHECK(frame(100) == 2 && is(R2, FX_ZONES, gun_of(g_hand.weapon)->pull, 10));
    g_hand.ready = 1;

    /* another gun with fewer rounds isn't a shot, even right after one */
    g_hand.shooting = 1;
    CHECK(frame(100) == 2 && g_fx.c[R2].mode == FX_VIBRATION);
    g_hand.weapon = CATTLEMAN;
    g_hand.rounds = 2;
    CHECK(frame(10) == 2 && is(R2, FX_ZONES, g->pull, 10));
    g_hand.shooting = 0;

    /* menus, cutscenes, loading, online: both let go at once, and come back after */
    for (i = 0; i < 4; i++) {
        *away[i] = 1;
        CHECK(frame(1) == 3 && !g_fx.c[L2].mode && !g_fx.c[R2].mode && !frame(2000));
        *away[i] = 0;
        CHECK(frame(100) == 3 && g_fx.c[R2].mode == FX_ZONES);
    }
    g_hand.control = 0;
    CHECK(frame(1) == 3 && !g_fx.c[R2].mode);
    g_hand.control = 1;
    CHECK(frame(100) == 3);
    g_ped = 0;
    CHECK(frame(1) == 3 && !g_fx.c[R2].mode);
    g_ped = 1234;
    CHECK(frame(100) == 3);
    g_hand.weapon = 0xa2719263; /* fists */
    CHECK(frame(1) == 3 && !g_fx.c[L2].mode && !g_fx.c[R2].mode);
    g_hand.weapon = 0;
    CHECK(!frame(100));
    g_hand.weapon = CATTLEMAN;
    CHECK(frame(100) == 3);
    CHECK(!script_triggers(&x, 0) && frame(1) == 3 && !g_fx.c[L2].mode && !g_fx.c[R2].mode); /* off */
    used = (uint32_t)g_sent;
    CHECK(!frame(5000) && g_sent == (int)used && player_ped() == 1234);
}

static void test_triggers_draw(void) {
    struct script x;
    uint8_t want[10];
    int i, step, last = 0;
    with_triggers(&x);
    g_hand.weapon = 0x88a8505c; /* the bow: heavier the longer R2 is held */
    CHECK(gun_of(g_hand.weapon)->kind == BOW && frame(16) == 3);
    memset(want, gun_of(g_hand.weapon)->slack, 10);
    want[0] = 0;
    CHECK(is(R2, FX_ZONES, want, 10));
    g_pad_in[0][9] = 255;
    for (i = 0; i < 100; i++) {
        frame(16);
        step = g_fx.c[R2].p[9];
        CHECK(!(g_fx.mask & 2) || (step >= last && step <= 8));
        last = g_fx.mask & 2 ? step : last;
    }
    CHECK(last == 8);
    g_pad_in[0][9] = 0; /* let go */
    CHECK(frame(100) & 2 && is(R2, FX_ZONES, want, 10));
    g_pad_in[0][9] = 255; /* the next arrow starts light again */
    frame(100);
    CHECK(frame(400) & 2 && g_fx.c[R2].p[9] > want[9] && g_fx.c[R2].p[9] < 8);
    g_pad_in[0][9] = 0;
    frame(100);

    g_hand.weapon = 0x7a8a724a; /* the lasso: thrown, then it pulls */
    CHECK(gun_of(g_hand.weapon)->kind == ROPE && frame(100) & 2);
    CHECK(is(R2, FX_ZONES, gun_of(g_hand.weapon)->pull, 10));
    g_pad_in[0][9] = 255;
    frame(100);
    CHECK(frame(2000) & 2 && g_fx.c[R2].p[9] == gun_of(g_hand.weapon)->tense);

    for (i = 0; i < (int)GUN_COUNT && GUNS[i].kind != AUTO;) /* the Gatling: one steady rattle */
        i++;
    g_hand.weapon = GUNS[i].hash;
    g_hand.rounds = 200;
    g_hand.ready = 1;
    frame(100);
    g_hand.shooting = 1;
    CHECK(frame(100) & 2 && g_fx.c[R2].mode == FX_VIBRATION && g_fx.c[R2].p[2] == GUNS[i].kick_hz);
    for (step = 0; step < 50; step++) {
        g_hand.rounds -= step % 9 == 0;
        frame(16);
        CHECK(!(g_fx.mask & 2) || g_fx.c[R2].mode == FX_VIBRATION);
    }
    g_hand.shooting = 0;
    CHECK(frame(300) & 2 && is(R2, FX_ZONES, GUNS[i].pull, 10));
}

static void test_triggers_pad(void) {
    struct script x;
    int before;
    with_triggers(&x);
    g_pad_ret = -1; /* no controller yet */
    CHECK(!frame(16) && !frame(16));
    g_pad_ret = 5;
    CHECK(!frame(16) && frame(1000) == 3); /* asked again a second later */
    g_fx_rc = -1; /* it refuses: again a second later, not every frame */
    g_hand.ready = 0;
    CHECK(frame(100) == 2);
    before = g_sent;
    CHECK(!frame(16) && !frame(500) && g_sent == before);
    g_fx_rc = 0;
    CHECK(frame(1000) == 3 && is(R2, FX_ZONES, gun_of(CATTLEMAN)->work, 10) && !frame(16));
    g_fx_rc = -1; /* letting go has to get through too */
    CHECK(!script_triggers(&x, 0) && frame(16) == 3 && !frame(16));
    g_fx_rc = 0;
    CHECK(frame(1000) == 3 && !g_fx.c[R2].mode && !frame(2000));
}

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
    CHECK(settings_load(&s, path) == -1 && s.fps == 60 && s.res == RES_4K_CB && !s.safe && !s.stats && s.triggers);
    s = (struct settings){120, RES_1080P, 1, SAFE_FPS_ONLY, 1, 1, 1, 1, 1};
    CHECK(!settings_save(&s, path) && !settings_load(&t, path) && !memcmp(&s, &t, sizeof(s)));
    s.triggers = 0; /* turned off stays off */
    CHECK(!settings_save(&s, path) && !settings_load(&t, path) && !t.triggers);
    FILE *f = fopen(path, "w"); /* edited by hand, badly */
    fputs("fps=144\r\nresolution=8k\nsafe_mode=9\nnonsense\n=\nresolution=1080p\r\n", f);
    fclose(f);
    CHECK(!settings_load(&t, path) && t.fps == 60 && t.res == RES_1080P && !t.safe);
    f = fopen(path, "w"); /* 0.1.0's file */
    fputs("fps60=0\nresolution=1440p\n", f);
    fclose(f);
    CHECK(!settings_load(&t, path) && !t.fps && t.res == RES_4K_CB); /* a mode that is gone */
    CHECK(t.triggers); /* it had none yet */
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

    int early = 0;
    settings_default(&s);
    CHECK(!extras_failed(&s, &early) && s.triggers && !early); /* closed later on */
    s.extras_pending = 1; /* closed within the minute: the player may have quit */
    CHECK(!extras_failed(&s, &early) && s.triggers && !s.extras_pending);
    s.extras_pending = 1; /* twice in a row */
    CHECK(extras_failed(&s, &early) && !s.triggers && !s.extras_pending);
    s.extras_pending = 1; /* they were off: it was quicksave, nothing to tell */
    CHECK(!extras_failed(&s, &early) && !s.extras_pending);
    settings_default(&s);
    s.extras_pending = 1; /* the console went down: no second chance */
    CHECK(extras_failed(&s, NULL) && !s.triggers && !s.extras_pending);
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
    CHECK(menu_input(&m, BTN_DOWN | BTN_RIGHT, &s) && s.res == RES_1080P);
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
                st.save = r + 1 + f / 60 * 2; /* every SAVE_* but the first */
                s.res = r;
                s.fps = f;
                s.safe = r % SAFE_COUNT;
                menu_render(&m, &s, &st, NULL, &o);
                for (int i = 0; i < VU_MENU_TEXTS; i++)
                    CHECK(strlen(o.menu_text[i].s) * o.menu_text[i].size * 0.52 <= 656);
                for (int i = 2; i < 2 + 2 * VU_MENU_ROWS; i += 2)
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

    s = st.active;
    m.row = 2; /* the triggers change right away */
    menu_input(&m, 0, &s);
    CHECK(menu_input(&m, BTN_RIGHT, &s) && !s.triggers);
    menu_input(&m, 0, &s);
    CHECK(menu_input(&m, BTN_RIGHT, &s) && s.triggers);
    menu_render(&m, &s, &st, NULL, &o);
    CHECK(!strcmp(o.menu_text[6].s, "TRIGGERS") && !strcmp(o.menu_text[7].s, "ON"));
    CHECK(!o.menu_text[VU_MENU_TEXTS - 1].s[0]);
    /* quicksave is a button, not a setting: only Cross, and nothing to store */
    m.row = 4;
    st.save = SAVE_NONE;
    menu_input(&m, 0, &s);
    CHECK(!menu_input(&m, BTN_RIGHT, &s) && !m.save);
    menu_input(&m, 0, &s);
    CHECK(!menu_input(&m, BTN_CROSS, &s) && m.save);
    menu_render(&m, &s, &st, NULL, &o);
    CHECK(!strcmp(o.menu_text[10].s, "QUICKSAVE") && !strcmp(o.menu_text[11].s, "PRESS CROSS"));
    st.save = SAVE_MISSION;
    menu_render(&m, &s, &st, NULL, &o);
    CHECK(!strcmp(o.menu_text[11].s, "NOT IN MISSIONS"));

    struct stats v = {120, 98, 83, 54, 65, 70, 2230, 40, 192, 13400, {7}, 14 * 60 + 5};
    st.w = 1920;
    st.h = 2160;
    menu_render(&m, &s, &st, &v, &o);
    CHECK(o.stats && o.bar[0] == 7 && !strcmp(o.stats_text[2].s, "2160P CB"));
    CHECK(!strcmp(o.stats_text[1].s, "14:05"));
    CHECK(!strcmp(o.stats_text[4].s, "120") && !strcmp(o.stats_text[8].s, "8.3MS"));
    CHECK(!strcmp(o.stats_text[13].s, "2.23GHZ") && !strcmp(o.stats_text[16].s, "13.0/16G"));
    CHECK(!strcmp(o.stats_text[19].s, "FAN 40%"));
    memset(&v, 0xff, sizeof(v)); /* nothing is known */
    st.w = st.h = 0;
    menu_render(&m, &s, &st, &v, &o);
    CHECK(!strcmp(o.stats_text[1].s, "PS5 HB"));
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
    test_script();
    test_save();
    test_trigger_table();
    test_triggers_install();
    test_triggers();
    test_triggers_draw();
    test_triggers_pad();
    test_shellcore();
    test_frames();
    test_settings();
    test_menu();
    puts("all tests passed");
    return 0;
}
