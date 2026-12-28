/* patch.c - the launch-time patches for Red Dead Redemption 2 v1.32 (PS4).
 *
 * The 60fps patch is Jao's 1.32 "Unlock FPS". The resolution sites, their
 * 64-byte contexts and the caves are from armanate/rdr2-60fps-runtime-patcher
 * (GPL-3.0). New here: the cave turns checkerboard rendering on or off, so
 * a 4K TV can have 1080p too. Only the game's own two sizes: anything else, and its
 * Resolution Scale, breaks the picture.
 *
 * Nothing is written unless every byte around every site is the clean 1.32
 * code. SPDX-License-Identifier: GPL-3.0-or-later */
#include <string.h>

#include "vu.h"

#define CTX_OFF 32 /* the site's place in its 64-byte context */
#define BASE_DEFAULT 0x400000u

/* RVAs: address - 0x400000 */
#define FPS_RVA 0x5453029u    /* cmove esi,eax: the flip rate argument */
#define SIZE_RVA 0x3865e8u    /* mov rax,[r12+0x1bc]; mov [video],rax */
#define SIZE_RESUME 0x3865f7u
#define SNAP_RVA 0x62512eu    /* je: keep the size snapped to a TV mode */
#define TAIL_RVA 0x7548000u   /* unused zeros at the end of the code */
#define TAIL_LEN 0x4000u
#define SIZE_CAVE 0x754bf00u
#define SIZES_RVA 0x83ec40cu  /* base W,H; scaled W,H; final W,H */
#define VIDEO_RVA 0x91affa8u  /* video mode W,H */

static const uint8_t FPS_CTX[64] = {
    0x89,0x04,0xe9,0x49,0xff,0xc5,0x4d,0x39,0xf5,0x0f,0x82,0xe8,0xfd,0xff,0xff,0x8b,
    0x05,0xb2,0xcf,0xd5,0x03,0x8b,0x3d,0xcc,0xd9,0xd6,0x03,0x8d,0x70,0xff,0x85,0xc0,
    0x0f,0x44,0xf0,0xe8,0x2f,0xad,0x70,0x01,0x85,0xc0,0x0f,0x88,0xac,0x10,0x00,0x00,
    0x44,0x8b,0x05,0x68,0xcf,0xd5,0x03,0x44,0x8b,0x0d,0x65,0xcf,0xd5,0x03,0x48,0x8d};
static const uint8_t SIZE_CTX[64] = {
    0xab,0xe3,0x08,0xff,0x90,0x18,0x01,0x00,0x00,0x84,0xc0,0x74,0x13,0x48,0x8b,0x05,
    0x04,0xab,0xe3,0x08,0x48,0x8d,0x3d,0xfd,0xaa,0xe3,0x08,0x31,0xf6,0xff,0x50,0x48,
    0x49,0x8b,0x84,0x24,0xbc,0x01,0x00,0x00,0x48,0x89,0x05,0xb1,0x99,0xe2,0x08,0xe8,
    0xd4,0xb2,0xff,0xff,0xc5,0xfa,0x11,0x85,0xc0,0xfe,0xff,0xff,0xe8,0x27,0xb7,0xff};
static const uint8_t SNAP_CTX[64] = {
    0x98,0x4c,0x01,0x00,0x00,0x48,0x8d,0xb5,0x50,0xff,0xff,0xff,0x48,0x8d,0x84,0x08,
    0x50,0x01,0x00,0x00,0x48,0x0f,0x47,0xf8,0xe8,0x35,0x3f,0xe3,0x04,0x48,0x85,0xc0,
    0x74,0x19,0xc5,0xfa,0x6f,0x00,0xc5,0xf9,0x7e,0xc1,0xc4,0xe3,0x79,0x16,0xc0,0x01,
    0xc4,0xc1,0x7a,0x7f,0x86,0x94,0x00,0x00,0x00,0xeb,0x0e,0x41,0x8b,0x8e,0x94,0x00};

struct site {
    const char *name;
    uint32_t rva, len;
    const uint8_t *ctx;
    uint8_t want[16];
};

enum site_state { SITE_CLEAN, SITE_OURS, SITE_OTHER, SITE_UNREADABLE };

static enum site_state site_read(uint32_t pid, uint64_t base, const struct site *s) {
    uint8_t cur[64];
    const uint32_t after = CTX_OFF + s->len;
    if (proc_read(pid, base + s->rva - CTX_OFF, cur, sizeof(cur)))
        return SITE_UNREADABLE;
    if (memcmp(cur, s->ctx, CTX_OFF) ||
        memcmp(cur + after, s->ctx + after, 64 - after))
        return SITE_OTHER;
    if (!memcmp(cur + CTX_OFF, s->ctx + CTX_OFF, s->len))
        return SITE_CLEAN;
    return memcmp(cur + CTX_OFF, s->want, s->len) ? SITE_OTHER : SITE_OURS;
}

int write_checked(uint32_t pid, uint64_t addr, const uint8_t *data, uint32_t len,
                  const char *what) {
    uint8_t cur[128];
    int t;
    for (t = 0; t < 3; t++) {
        if (!proc_write(pid, addr, data, len) && !proc_read(pid, addr, cur, len) &&
            !memcmp(cur, data, len)) {
            logmsg("%s: %u bytes at 0x%llx", what, len, (unsigned long long)addr);
            return 0;
        }
        sleep_ms(20);
    }
    logmsg("%s: write failed at 0x%llx", what, (unsigned long long)addr);
    return -1;
}

static int all_zero(const uint8_t *p, uint32_t n) {
    while (n--)
        if (*p++)
            return 0;
    return 1;
}

/* ------------------------------------------------------------- the caves */

static uint32_t put(uint8_t *out, uint32_t n, const void *bytes, uint32_t len) {
    memcpy(out + n, bytes, len);
    return n + len;
}

/* rel32 at out[n], relative to its end; `at` is where out[0] will live */
static uint32_t put_rel(uint8_t *out, uint32_t n, uint64_t at, uint64_t target) {
    const int32_t rel = (int32_t)(int64_t)(target - (at + n + 4));
    return put(out, n, &rel, 4);
}

/* mov dword [r12+disp], v */
static uint32_t put_set(uint8_t *out, uint32_t n, uint32_t disp, uint32_t v) {
    n = put(out, n, "\x41\xc7\x84\x24", 4);
    n = put(out, n, &disp, 4);
    return put(out, n, &v, 4);
}

/* r12 = the settings node being applied. Sets its screen size and
 * checkerboard flag, then does what the site did. */
static uint32_t build_size_cave(uint64_t base, const struct res_mode *m, uint8_t *out) {
    const uint64_t at = base + SIZE_CAVE;
    uint32_t n = put_set(out, 0, 0x1bc, m->w);
    n = put_set(out, n, 0x1c0, m->h);
    n = put(out, n, "\x41\xc6\x84\x24\xe9\x00\x00\x00", 8); /* mov byte [r12+0xe9], cb */
    out[n++] = m->cb;
    n = put(out, n, "\x49\x8b\x84\x24\xbc\x01\x00\x00", 8); /* mov rax, [r12+0x1bc] */
    n = put(out, n, "\x48\x89\x05", 3);                     /* mov [video], rax */
    n = put_rel(out, n, at, base + VIDEO_RVA);
    out[n++] = 0xe9;
    return put_rel(out, n, at, base + SIZE_RESUME);
}

static void build_jmp(uint64_t base, struct site *s, uint32_t cave) {
    s->want[0] = 0xe9;
    put_rel(s->want, 1, base + s->rva, base + cave);
    memset(s->want + 5, 0x90, s->len - 5);
}

/* --------------------------------------------------------------- patches */

int patch_find_base(uint32_t pid, uint64_t *base) {
    uint8_t cur[CTX_OFF];
    int t;
    for (t = 0; t < 300; t++) { /* 3 s: the game may still be loading */
        *base = BASE_DEFAULT;
        if (!proc_read(pid, *base + SIZE_RVA - CTX_OFF, cur, sizeof(cur)) &&
            !memcmp(cur, SIZE_CTX, sizeof(cur)))
            return 0;
        if (!proc_base(pid, base) && *base != BASE_DEFAULT &&
            !proc_read(pid, *base + SIZE_RVA - CTX_OFF, cur, sizeof(cur)) &&
            !memcmp(cur, SIZE_CTX, sizeof(cur)))
            return 0;
        sleep_ms(10);
    }
    return -1;
}

enum patch_rc patch_resolution(uint32_t pid, uint64_t base, const struct res_mode *m) {
    static uint8_t tail[TAIL_LEN];
    struct site st[2] = {
        {"mode snap", SNAP_RVA, 2, SNAP_CTX, {0xeb, 0x19}},
        {"size", SIZE_RVA, 15, SIZE_CTX, {0}},
    };
    uint8_t size_cave[64];
    uint32_t size_len, sizes[6], video, i;
    int clean = 0, same = 1;

    if (!m->w)
        return P_OFF;
    build_jmp(base, &st[1], SIZE_CAVE);
    size_len = build_size_cave(base, m, size_cave);

    if (proc_read(pid, base + TAIL_RVA, tail, sizeof(tail)))
        return P_UNREADABLE;
    for (i = 0; i < 2; i++) {
        const enum site_state s = site_read(pid, base, &st[i]);
        if (s == SITE_UNREADABLE)
            return P_UNREADABLE;
        if (s == SITE_OTHER) {
            logmsg("resolution: %s isn't the clean 1.32 code", st[i].name);
            return P_MISMATCH;
        }
        clean += s == SITE_CLEAN;
        same &= s == SITE_OURS;
    }
    if (clean != 2) {
        same &= !memcmp(tail + (SIZE_CAVE - TAIL_RVA), size_cave, size_len);
        return same ? P_ALREADY : P_LATE;
    }
    if (!all_zero(tail, sizeof(tail))) {
        logmsg("resolution: another patch uses the space after the game code");
        return P_MISMATCH;
    }
    if (proc_read(pid, base + SIZES_RVA, sizes, sizeof(sizes)) ||
        proc_read(pid, base + VIDEO_RVA, &video, sizeof(video)))
        return P_UNREADABLE;
    if (video || !all_zero((const uint8_t *)sizes, sizeof(sizes)))
        return P_LATE;

    /* the cave first, the jump that reaches it last */
    if (write_checked(pid, base + SIZE_CAVE, size_cave, size_len, "size cave"))
        return P_FAILED;
    for (i = 0; i < 2; i++) {
        if (write_checked(pid, base + st[i].rva, st[i].want, st[i].len, st[i].name)) {
            while (i--) /* never leave half of it in */
                write_checked(pid, base + st[i].rva, st[i].ctx + CTX_OFF, st[i].len, "undo");
            return P_FAILED;
        }
    }
    return P_ON;
}

enum patch_rc patch_fps(uint32_t pid, uint64_t base) {
    const struct site s = {"60 fps", FPS_RVA, 3, FPS_CTX, {0x31, 0xf6, 0x90}};
    switch (site_read(pid, base, &s)) { /* xor esi,esi; nop */
    case SITE_OURS:
        return P_ALREADY;
    case SITE_OTHER:
        return P_MISMATCH;
    case SITE_UNREADABLE:
        return P_UNREADABLE;
    case SITE_CLEAN:
        break;
    }
    return write_checked(pid, base + s.rva, s.want, s.len, s.name) ? P_FAILED : P_ON;
}

int patch_check_size(uint32_t pid, uint64_t base, const struct res_mode *m,
                     uint32_t *w, uint32_t *h) {
    uint32_t sz[6];
    if (proc_read(pid, base + SIZES_RVA, sz, sizeof(sz)) || !sz[5])
        return 0;
    *w = sz[2];
    *h = sz[3];
    if (!m->w)
        return 1;
    /* checkerboard renders half the final width */
    return sz[4] == m->w && sz[5] == m->h && (sz[0] != sz[4]) == m->cb ? 1 : -1;
}
