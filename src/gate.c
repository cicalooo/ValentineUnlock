/* gate.c - puts gate_blob.c in the running game and points the game's
 * controller imports at it. Installed only once the game is drawing, never
 * during launch. SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "gate_blob.h" /* generated: GATE_BLOB, GATE_READ_STATE, GATE_READ */
#include "gate_ctl.h"
#include "vu.h"

#define BLOB_RVA 0x754b000u     /* in the unused zeros after the game code */
#define RATE_CALL_RVA 0x545302cu /* call sceVideoOutSetFlipRate */
#define HANDLE_RVA 0x91c09f0u   /* what the mov edi before it loads */
#define PLT_SPAN 0x10000u       /* searched on both sides of that import */

/* import stub: jmp [rip+slot]; push n; jmp plt0 */
static int is_plt(const uint8_t *p) {
    return p[0] == 0xff && p[1] == 0x25 && p[6] == 0x68 && p[11] == 0xe9;
}

static uint64_t plt_slot(uint64_t addr, const uint8_t *p) {
    int32_t rel;
    memcpy(&rel, p + 2, 4);
    return addr + 6 + (int64_t)rel;
}

/* the import table slots that hold want[0..1] */
static void find_slots(uint32_t pid, uint64_t plt, const uint64_t want[2],
                       uint64_t slot[2]) {
    static uint8_t page[0x1000];
    uint64_t at, value;
    uint32_t i;
    int k;
    for (at = (plt - PLT_SPAN) & ~0xfffull; at < plt + PLT_SPAN; at += sizeof(page)) {
        if (proc_read(pid, at, page, sizeof(page)))
            continue;
        for (i = 0; i < sizeof(page); i += 16) {
            if (!is_plt(page + i) ||
                proc_read(pid, plt_slot(at + i, page + i), &value, 8))
                continue;
            for (k = 0; k < 2; k++)
                if (want[k] && value == want[k])
                    slot[k] = plt_slot(at + i, page + i);
        }
    }
}

int gate_install(struct gate *g, uint32_t pid, uint64_t base) {
    const uint64_t blob = base + BLOB_RVA;
    const uint64_t pad[2] = {proc_sym(pid, "libScePad.sprx", "scePadReadState"),
                             proc_sym(pid, "libScePad.sprx", "scePadRead")};
    const uint64_t hook[2] = {blob + GATE_READ_STATE, blob + GATE_READ};
    uint8_t buf[sizeof(GATE_BLOB)], cur[sizeof(GATE_BLOB)], call[5], stub[16];
    uint64_t slot[2] = {0, 0}, plt, value;
    struct gate_ctl ctl = {0};
    int32_t rel;
    uint32_t i;
    int k, hooked = 0;

    memset(g, 0, sizeof(*g));
    if (proc_read(pid, base + RATE_CALL_RVA, call, 5) || call[0] != 0xe8)
        return -1;
    memcpy(&rel, call + 1, 4);
    plt = base + RATE_CALL_RVA + 5 + (int64_t)rel;
    if (proc_read(pid, plt, stub, sizeof(stub)) || !is_plt(stub) ||
        proc_read(pid, plt_slot(plt, stub), &ctl.set_rate, 8)) {
        logmsg("gate: the import table isn't where 1.32 has it");
        return -1;
    }
    find_slots(pid, plt, pad, slot);
    if (!slot[0] && !slot[1]) {
        logmsg("gate: the game's controller import wasn't found");
        return -1;
    }
    if (proc_read(pid, blob, cur, sizeof(cur)))
        return -1;
    for (i = 0; i < sizeof(cur); i++)
        if (cur[i]) {
            logmsg("gate: another patch uses the space it needs");
            return -1;
        }

    ctl.read_state = pad[0];
    ctl.read = pad[1];
    ctl.handle = base + HANDLE_RVA;
    memcpy(buf, GATE_BLOB, sizeof(buf));
    memcpy(buf, &ctl, sizeof(ctl));
    if (proc_write(pid, blob, buf, sizeof(buf)) ||
        proc_read(pid, blob, cur, sizeof(cur)) || memcmp(cur, buf, sizeof(buf))) {
        logmsg("gate: write failed");
        return -1;
    }
    for (k = 0; k < 2; k++) {
        if (!slot[k])
            continue;
        if (!proc_write(pid, slot[k], &hook[k], 8) &&
            !proc_read(pid, slot[k], &value, 8) && value == hook[k])
            hooked++;
        else
            logmsg("gate: import %d couldn't be changed", k);
    }
    if (!hooked)
        return -1;
    g->pid = pid;
    g->ctl = blob;
    logmsg("gate: installed at 0x%llx, %d import(s)", (unsigned long long)blob, hooked);
    return 0;
}

static int set32(const struct gate *g, size_t off, uint32_t v) {
    return g->ctl ? proc_write(g->pid, g->ctl + off, &v, 4) : -1;
}

int gate_block(const struct gate *g, int on) {
    return set32(g, offsetof(struct gate_ctl, block), on != 0);
}

int gate_hold(const struct gate *g, uint32_t n) {
    const int rc = set32(g, offsetof(struct gate_ctl, vblanks), n);
    sleep_ms(300); /* a few controller reads: the call has been made */
    return set32(g, offsetof(struct gate_ctl, vblanks), 0) || rc;
}
