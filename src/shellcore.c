/* shellcore.c - lets RDR2 have a 120 Hz output.
 *
 * SceShellCore only gives 120 Hz to games whose param.sfo asks for it
 * (ATTRIBUTE3), which RDR2's doesn't. This wraps the calls that read a game's
 * ATTRIBUTE3 and adds the 120 Hz bits for RDR2's title IDs, in memory, until
 * the PS5 restarts. Finding the calls, the wrapper and the write are nexHEN's
 * (ItsJokerZz, GPL-3.0, video_output.cpp), cut down to these four titles.
 * Nothing is written unless everything is found where it belongs.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <elf.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

#include "vu.h"

#ifndef SHELLCORE_ELF
#define SHELLCORE_ELF "/system/vsh/SceShellCore.elf"
#endif

int proc_pid(const char *name); /* mem.c */
int kernel_proc_copyout(pid_t pid, intptr_t addr, void *buf, size_t len);
intptr_t kernel_dynlib_mapbase_addr(pid_t pid, uint32_t handle);
int kernel_get_vmem_protection(pid_t pid, intptr_t addr, size_t len);
int kernel_mprotect(pid_t pid, intptr_t addr, size_t size, int prot);
uint32_t kernel_get_fw_version(void);
int pt_attach(pid_t pid);
int pt_detach(pid_t pid, int sig);
int pt_copyin(pid_t pid, const void *buf, intptr_t addr, size_t len);
int pt_copyout(pid_t pid, intptr_t addr, void *buf, size_t len);

/* Three ways in, one per wrapped call: rdi = title, and the game's info in rcx
 * for the first one on firmware 9.00 and later, else in rdx. After the call,
 * the bits are added if it's "CUSA" and one of the four numbers below, folded
 * into 32 bits. */
__asm__(
    ".pushsection .rodata\n"
    ".intel_syntax noprefix\n"
    ".p2align 4\n"
    ".globl sc_stub, sc_field, sc_stub_end\n"
    ".hidden sc_stub, sc_field, sc_stub_end\n"
    "sc_stub:\n"
    ".rept 3\n"
    "  push rdi\n"
    "  push rdx\n" /* SC_INFO */
    "  push rax\n"
    "  .byte 0xe8\n" /* SC_CALL */
    "  .long 0\n"
    "  jmp 2f\n"
    ".endr\n"
    "2:\n"
    "  pop rcx\n"
    "  pop rcx\n"
    "  pop rdx\n"
    "  test eax, eax\n"
    "  js 3f\n"
    "  test rcx, rcx\n"
    "  je 3f\n"
    "1:\n"
    "  cmp byte ptr [rdx], 0\n"
    "  je 3f\n"
    "  cmp word ptr [rdx], 0x4153\n" /* "SA" */
    "  lea rdx, [rdx + 1]\n"
    "  jne 1b\n"
    "  cmp byte ptr [rdx - 2], 0x55\n" /* "U" */
    "  jne 3f\n"
    "  movzx esi, byte ptr [rdx + 5]\n"
    "  shl esi, 4\n"
    "  xor esi, dword ptr [rdx + 1]\n"
    "  cmp esi, 0x34303020\n" /* 03041 */
    "  je 4f\n"
    "  cmp esi, 0x31353ba0\n" /* 08519 */
    "  je 4f\n"
    "  cmp esi, 0x36353bb0\n" /* 08568 */
    "  je 4f\n"
    "  cmp esi, 0x393636b1\n" /* 15698 */
    "  je 4f\n"
    "3:\n"
    "  ret\n"
    "4:\n"
    "  .byte 0x81, 0x89\n" /* or dword ptr [rcx + field], 0x40040 */
    "sc_field:\n"
    "  .long 0\n"
    "  .long 0x40040\n"
    "  ret\n"
    "sc_stub_end:\n"
    ".att_syntax prefix\n"
    ".popsection\n");
extern const uint8_t sc_stub[], sc_field[], sc_stub_end[];

#define SC_ENTRY 10 /* bytes per way in */
#define SC_INFO 1
#define SC_CALL 3
#define PUSH_RCX 0x51
#define PAGE 0x4000u
#define CHUNK 0x40000u
#define MAGIC 0x3032315f54564b56ull
#define CALLS 3

struct block { /* at the end of the last code page */
    uint8_t code[240];
    uint64_t magic;
    uint32_t sites[CALLS], reserved;
};
_Static_assert(sizeof(struct block) == 0x108, "nexHEN found room for this much");

struct image {
    pid_t pid;
    uint64_t base;
    uint64_t text, text_end;
    Elf64_Phdr data[16];
    int ndata;
};

static int32_t rel32(const uint8_t *p) {
    int32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* ------------------------------------------------- finding SceShellCore */

/* the program headers aren't encrypted: after the SELF header and segments */
static int read_headers(struct image *im) {
    uint8_t self[32];
    uint16_t segments;
    Elf64_Ehdr eh;
    Elf64_Phdr ph;
    off_t at;
    int i, ok = 0;
    const int fd = open(SHELLCORE_ELF, O_RDONLY);
    if (fd < 0)
        return -1;
    if (pread(fd, self, sizeof(self), 0) != (ssize_t)sizeof(self))
        goto out;
    if (memcmp(self, "\x4f\x15\x3d\x1d", 4) && memcmp(self, "\x54\x14\xf5\xee", 4))
        goto out;
    memcpy(&segments, self + 24, 2);
    at = (off_t)sizeof(self) + 32 * (off_t)segments;
    if (pread(fd, &eh, sizeof(eh), at) != (ssize_t)sizeof(eh) || memcmp(eh.e_ident, ELFMAG, 4))
        goto out;
    for (i = 0; i < eh.e_phnum; i++) {
        if (pread(fd, &ph, sizeof(ph), at + (off_t)(sizeof(eh) + (size_t)i * sizeof(ph))) !=
            (ssize_t)sizeof(ph))
            goto out;
        if (ph.p_type != PT_LOAD)
            continue;
        if (ph.p_flags & PF_X) {
            im->text = ph.p_vaddr;
            im->text_end = ph.p_vaddr + ph.p_memsz;
        } else if (ph.p_filesz && im->ndata < 16) {
            im->data[im->ndata++] = ph;
        }
    }
    ok = im->text_end > im->text && im->ndata;
out:
    close(fd);
    return ok ? 0 : -1;
}

static int peek(const struct image *im, uint64_t at, void *out, size_t len) {
    return kernel_proc_copyout(im->pid, (intptr_t)(im->base + at), out, len);
}

/* calls visit() for every offset in [start, end) that has `need` bytes left */
typedef void (*visit_fn)(const uint8_t *p, uint64_t at, void *arg);
static int scan(const struct image *im, uint64_t start, uint64_t end, size_t need,
                visit_fn visit, void *arg) {
    static uint8_t buf[CHUNK + 32];
    uint64_t at, i, len;
    for (at = start; at < end; at += CHUNK) {
        len = end - at < CHUNK + need - 1 ? end - at : CHUNK + need - 1;
        if (peek(im, at, buf, len))
            return -1;
        for (i = 0; i < CHUNK && i + need <= len; i++)
            visit(buf + i, at + i, arg);
    }
    return 0;
}

/* ---------------------------------------------------- finding the calls */

#define MAX_NAMES 16
#define MAX_USES 64
#define MAX_FUNCTIONS 16
#define MAX_CALLERS 8

struct function {
    uint64_t start;
    uint32_t field; /* where it keeps ATTRIBUTE3 in the game's info */
    int ncallers;
    uint64_t callers[MAX_CALLERS];
};
struct search {
    uint64_t names[MAX_NAMES], uses[MAX_USES];
    struct function fn[MAX_FUNCTIONS];
    int nnames, nuses, nfn;
};

static void find_name(const uint8_t *p, uint64_t at, void *arg) {
    struct search *s = arg;
    if (!memcmp(p, "\0ATTRIBUTE3", 12) && s->nnames < MAX_NAMES)
        s->names[s->nnames++] = at + 1;
}

/* lea rsi, [rip + "ATTRIBUTE3"] */
static void find_use(const uint8_t *p, uint64_t at, void *arg) {
    struct search *s = arg;
    int i;
    if (p[0] != 0x48 || p[1] != 0x8d || p[2] != 0x35)
        return;
    for (i = 0; i < s->nnames; i++)
        if (at + 7 + (uint64_t)(int64_t)rel32(p + 3) == s->names[i] && s->nuses < MAX_USES)
            s->uses[s->nuses++] = at;
}

static void find_caller(const uint8_t *p, uint64_t at, void *arg) {
    struct search *s = arg;
    int i;
    if (p[0] != 0xe8)
        return;
    for (i = 0; i < s->nfn; i++)
        if (at + 5 + (uint64_t)(int64_t)rel32(p + 1) == s->fn[i].start) {
            if (s->fn[i].ncallers < MAX_CALLERS)
                s->fn[i].callers[s->fn[i].ncallers] = at;
            s->fn[i].ncallers++;
        }
}

static int has_pair(const uint8_t *p, size_t len, uint8_t a, uint8_t b) {
    for (; len > 1; p++, len--)
        if (p[0] == a && p[1] == b)
            return 1;
    return 0;
}

/* the offset in the first "mov [reg + disp32], r32" */
static uint32_t stored_field(const uint8_t *p, size_t len) {
    size_t i;
    for (i = 0; i + 8 <= len; i++) {
        if (p[i] != 0x89)
            continue;
        if (p[i + 1] == 0x84 && p[i + 2] == 0x24)
            return (uint32_t)rel32(p + i + 3);
        if (p[i + 1] >= 0x80 && p[i + 1] <= 0x87 && p[i + 1] != 0x84)
            return (uint32_t)rel32(p + i + 2);
    }
    return 0;
}

/* the function around the use at `lea`: its start, and the field if this is
 * the one that stores the value */
static int read_function(const struct image *im, uint64_t lea, struct function *f) {
    static uint8_t buf[0x2000 + 0x80];
    const size_t before = lea - im->text < 0x2000 ? (size_t)(lea - im->text) : 0x2000;
    const uint8_t *here = buf + before, *call;
    size_t i;
    memset(f, 0, sizeof(*f));
    if (before < 24 || lea + 0x80 > im->text_end || peek(im, lea - before, buf, before + 0x80))
        return -1;
    call = memchr(here + 7, 0xe8, 32 - 7);
    if (call && !has_pair(here - 12, (size_t)(call - here) + 12, 0x31, 0xc9) &&
        has_pair(here - 24, (size_t)(call - here) + 24, 0x31, 0xd2))
        f->field = stored_field(call + 5, 60);
    if (f->field < 0x100 || f->field >= 0x1000)
        f->field = 0;
    for (i = before - 3; i-- > 0;) /* push rbp; mov rbp, rsp */
        if (!memcmp(buf + i, "\x55\x48\x89\xe5", 4)) {
            f->start = lea - before + i;
            return 0;
        }
    return -1;
}

/* fills sites[0..n-1]; returns n, or 0 */
static int find_calls(const struct image *im, uint32_t sites[CALLS], uint32_t *field) {
    static struct search s;
    struct function f;
    int i, k, n = 0;
    memset(&s, 0, sizeof(s));
    for (i = 0; i < im->ndata; i++)
        if (scan(im, im->data[i].p_vaddr, im->data[i].p_vaddr + im->data[i].p_filesz, 12,
                 find_name, &s))
            return 0;
    if (!s.nnames || scan(im, im->text, im->text_end, 7, find_use, &s))
        return 0;
    for (i = 0; i < s.nuses; i++) {
        if (read_function(im, s.uses[i], &f))
            continue;
        for (k = 0; k < s.nfn && s.fn[k].start != f.start; k++)
            ;
        if (k == s.nfn && k < MAX_FUNCTIONS)
            s.fn[s.nfn++] = f;
        else if (k < s.nfn && f.field)
            s.fn[k].field = f.field;
    }
    if (!s.nfn || scan(im, im->text, im->text_end, 5, find_caller, &s))
        return 0;
    for (i = 0; i < s.nfn; i++) /* exactly one stores it and is called once */
        if (s.fn[i].field && s.fn[i].ncallers == 1) {
            sites[0] = (uint32_t)s.fn[i].callers[0];
            *field = s.fn[i].field;
            n++;
        }
    if (n != 1)
        return 0;
    for (i = 0; i < s.nfn; i++) /* and the ones right after that call */
        for (k = 0; k < s.fn[i].ncallers && k < MAX_CALLERS; k++)
            if (s.fn[i].callers[k] > sites[0] && s.fn[i].callers[k] - sites[0] < 0x400) {
                if (n < CALLS)
                    sites[n] = (uint32_t)s.fn[i].callers[k];
                n++;
            }
    return n > CALLS ? 1 : n;
}

/* ------------------------------------------------------------- writing */

/* SceShellCore is stopped here */
static int write_code(const struct image *im, uint64_t at, const void *data, size_t len) {
    const uint64_t addr = im->base + at, page = addr & ~(uint64_t)(PAGE - 1);
    const size_t size = (size_t)(((addr + len + PAGE - 1) & ~(uint64_t)(PAGE - 1)) - page);
    const int prot = kernel_get_vmem_protection(im->pid, (intptr_t)page, size);
    uint8_t cur[sizeof(struct block)];
    int ok;
    if (prot < 0 || !(prot & PROT_EXEC) ||
        kernel_mprotect(im->pid, (intptr_t)page, size, PROT_READ | PROT_WRITE | PROT_EXEC))
        return -1;
    ok = !pt_copyin(im->pid, data, (intptr_t)addr, len) &&
         !pt_copyout(im->pid, (intptr_t)addr, cur, len) && !memcmp(cur, data, len);
    kernel_mprotect(im->pid, (intptr_t)page, size, prot);
    return ok ? 0 : -1;
}

static void encode_call(uint8_t out[5], uint64_t at, uint64_t target) {
    const int32_t rel = (int32_t)(int64_t)(target - at - 5);
    out[0] = 0xe8;
    memcpy(out + 1, &rel, 4);
}

/* the block is there and the calls really go through it */
static int in_place(const struct image *im, uint64_t at, const struct block *b) {
    uint8_t call[5], cur[5];
    int i;
    if (b->magic != MAGIC || !b->sites[0])
        return 0;
    for (i = 0; i < CALLS && b->sites[i]; i++) {
        encode_call(call, b->sites[i], at + (uint64_t)i * SC_ENTRY);
        if (peek(im, b->sites[i], cur, 5) || memcmp(cur, call, 5))
            return 0;
    }
    return 1;
}

int shellcore_allow_120(void) {
    static const struct block empty;
    struct image im;
    struct block b;
    uint32_t sites[CALLS] = {0}, field = 0;
    uint8_t was[CALLS][5], call[5], cur[5];
    uint64_t at, target;
    int i, n, ok, step = 0;

    memset(&im, 0, sizeof(im));
    im.pid = proc_pid("SceShellCore");
    im.base = im.pid > 0 ? (uint64_t)kernel_dynlib_mapbase_addr(im.pid, 0) : 0;
    if (!im.base || read_headers(&im)) {
        logmsg("120 Hz: SceShellCore can't be read (pid %d)", (int)im.pid);
        return -1;
    }
    at = ((im.text_end + PAGE - 1) & ~(uint64_t)(PAGE - 1)) - sizeof(b);
    if (peek(&im, at, &b, sizeof(b))) {
        logmsg("120 Hz: SceShellCore's code can't be read");
        return -1;
    }
    if (in_place(&im, at, &b)) {
        logmsg("120 Hz: SceShellCore allows it for RDR2 already");
        return 0;
    }
    if (b.magic == MAGIC) /* left by a try that failed */
        b = empty;
    if (memcmp(&b, &empty, sizeof(b))) {
        logmsg("120 Hz: another tool has changed SceShellCore already");
        return -1;
    }
    if (!(n = find_calls(&im, sites, &field))) {
        logmsg("120 Hz: SceShellCore's game information wasn't found on this firmware");
        return -1;
    }

    memcpy(b.code, sc_stub, (size_t)(sc_stub_end - sc_stub));
    memcpy(b.code + (sc_field - sc_stub), &field, 4);
    if (kernel_get_fw_version() >> 16 >= 0x900)
        b.code[SC_INFO] = PUSH_RCX;
    for (i = 0; i < n; i++) {
        const uint64_t from = at + (uint64_t)i * SC_ENTRY + SC_CALL;
        if (peek(&im, sites[i], was[i], 5) || was[i][0] != 0xe8)
            return -1;
        target = sites[i] + 5 + (uint64_t)(int64_t)rel32(was[i] + 1);
        if (target >= at) {
            logmsg("120 Hz: SceShellCore is half changed; restart the PS5");
            return -1;
        }
        encode_call(b.code + i * SC_ENTRY + SC_CALL, from, target);
        b.sites[i] = sites[i];
    }
    b.magic = MAGIC;

    if (pt_attach(im.pid)) {
        logmsg("120 Hz: couldn't stop SceShellCore");
        return -1;
    }
    ok = !write_code(&im, at, &b, sizeof(b));
    for (i = 0; ok && i < n; i++) {
        step = i + 1;
        encode_call(call, sites[i], at + (uint64_t)i * SC_ENTRY);
        /* through the kernel: the code can't be read by a debugger, only run */
        ok = !peek(&im, sites[i], cur, 5) && !memcmp(cur, was[i], 5) &&
             !write_code(&im, sites[i], call, 5);
        if (!ok) /* all or nothing */
            for (; i >= 0; i--)
                write_code(&im, sites[i], was[i], 5);
    }
    if (pt_detach(im.pid, 0) && pt_detach(im.pid, 0))
        logmsg("120 Hz: couldn't let SceShellCore go on");
    ok = ok && in_place(&im, at, &b);
    if (ok)
        logmsg("120 Hz: SceShellCore allows it for RDR2 (%d calls, first 0x%x, field 0x%x)", n,
               sites[0], field);
    else
        logmsg("120 Hz: SceShellCore couldn't be changed: write %d of %d (0 = the block), "
               "protection %d", step, n,
               kernel_get_vmem_protection(im.pid, (intptr_t)(im.base + sites[0]), 5));
    return ok ? 0 : -1;
}
