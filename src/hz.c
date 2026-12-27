/* hz.c - 120 Hz: the game asks for a 120 Hz output, and its loops stop
 * sleeping 10 ms at a time. The sites are from the public 1.32 "Unlock FPS
 * 120fps" patch by Criminal, Joey85 and Jao.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <stddef.h>
#include <string.h>

#include <ps5/nid.h>

#include "dynlib.h"
#include "hz_blob.h" /* generated: HZ_BLOB, HZ_OPEN, HZ_BUFFERS */
#include "hz_ctl.h"
#include "import_slots.h"
#include "sites120.h"
#include "vu.h"

int kernel_dynlib_handle(int pid, const char *basename, uint32_t *handle);

#define BLOB_RVA 0x754b400u  /* unused zeros at the end of the code */
#define YIELD_RVA 0x6b5dc30u /* the import the sleeps are replaced with */
#define SLEEPS (sizeof(SLEEP_SITES) / sizeof(SLEEP_SITES[0]))
#define EXTRAS 2
#define SITES (SLEEPS + EXTRAS)

/* ---------------------------------------------------------- video output */

int hz_install(uint32_t pid, uint64_t base) {
    static const char *const names[2] = {"sceVideoOutOpen", "sceVideoOutRegisterBuffers"};
    const uint64_t blob = base + BLOB_RVA;
    const uint64_t hook[2] = {blob + HZ_OPEN, blob + HZ_BUFFERS};
    uint8_t buf[sizeof(HZ_BLOB)], cur[sizeof(HZ_BLOB)], zero[sizeof(HZ_BLOB)] = {0};
    char nid[2][12];
    const char *nids[2] = {nid[0], nid[1]};
    struct import_slot slot[8];
    struct hz_ctl ctl = {0};
    dynlib_obj_t obj;
    uint32_t handle;
    uint64_t v, fn[2];
    int i, t, n = -1, hooked;

    for (i = 0; i < 2; i++)
        nid_encode(names[i], nid[i]);
    for (t = 0; t < 100; t++) { /* 2 s: its libraries may still be loading */
        fn[0] = ctl.open = proc_sym(pid, "libSceVideoOut.sprx", names[0]);
        fn[1] = ctl.buffers = proc_sym(pid, "libSceVideoOut.sprx", names[1]);
        ctl.supported = proc_sym(pid, "libSceVideoOut.sprx", "sceVideoOutIsOutputSupported");
        ctl.configure = proc_sym(pid, "libSceVideoOut.sprx", "sceVideoOutConfigureOutput");
        if (ctl.open && ctl.buffers && ctl.supported && ctl.configure &&
            !kernel_dynlib_handle((int)pid, "eboot.bin", &handle) &&
            !kernel_dynlib_obj((int)pid, handle, &obj) &&
            (n = import_slots_find(obj.dynsec, obj.mapbase, obj.mapsize, nids, 2, slot, 8)) > 0)
            break;
        sleep_ms(20);
    }
    if (n <= 0) {
        logmsg("120 Hz: the game's video imports weren't found");
        return -1;
    }
    memcpy(buf, HZ_BLOB, sizeof(buf));
    memcpy(buf, &ctl, sizeof(ctl));
    if (proc_read(pid, blob, cur, sizeof(cur)))
        return -1;
    if (memcmp(cur, buf, sizeof(buf))) {
        if (memcmp(cur, zero, sizeof(cur))) {
            logmsg("120 Hz: the space after the game code is in use");
            return -1;
        }
        if (proc_write(pid, blob, buf, sizeof(buf)) ||
            proc_read(pid, blob, cur, sizeof(cur)) || memcmp(cur, buf, sizeof(buf))) {
            logmsg("120 Hz: write failed");
            return -1;
        }
    }
    /* the loader may still be filling the table in: look again for 500 ms */
    for (t = 0; t < 25; t++) {
        for (i = hooked = 0; i < n; i++) {
            const size_t k = slot[i].which;
            if (proc_read(pid, slot[i].addr, &v, 8))
                continue;
            if (v != hook[k] && import_slot_ready((int)pid, slot[i].addr, v, fn[k]) &&
                !proc_write(pid, slot[i].addr, &hook[k], 8) &&
                proc_read(pid, slot[i].addr, &v, 8))
                continue;
            hooked += v == hook[k];
        }
        sleep_ms(20);
    }
    logmsg("120 Hz: %d of %d video imports hooked", hooked, n);
    /* PS4 games can switch HDR on with this call, which might undo ours */
    nid_encode("sceVideoOutConfigureOutputMode_", nid[0]);
    logmsg("120 Hz: the game's own output mode call: %d",
           import_slots_find(obj.dynsec, obj.mapbase, obj.mapsize, nids, 1, slot, 8));
    return hooked;
}

/* -------------------------------------------------------- the 120 patch */

struct change {
    uint32_t rva, len;
    uint8_t want[10];
};

static struct change change_at(uint32_t i) {
    static const struct change extra[EXTRAS] = {
        {0x53ebd10, 6, {0x41, 0xb9, 0, 0, 0, 0}}, /* mov r9d, 0 */
        {0x5453102, 6, {0x41, 0xb9, 0, 0, 0, 0}},
    };
    struct change c = {0, 10, {0xe8, 0, 0, 0, 0, 0x0f, 0x1f, 0x44, 0, 0}}; /* call; nop */
    int32_t rel;
    if (i >= SLEEPS)
        return extra[i - SLEEPS];
    c.rva = SLEEP_SITES[i];
    rel = (int32_t)(YIELD_RVA - (c.rva + 5));
    memcpy(c.want + 1, &rel, 4);
    return c;
}

/* mov edi, <microseconds>; call */
static int is_sleep(const uint8_t *p) {
    return p[0] == 0xbf && p[5] == 0xe8;
}

static int write_back(uint32_t pid, uint64_t addr, const uint8_t *data, uint32_t len) {
    uint8_t cur[10];
    int t;
    for (t = 0; t < 3; t++)
        if (!proc_write(pid, addr, data, len) && !proc_read(pid, addr, cur, len) &&
            !memcmp(cur, data, len))
            return 0;
    return -1;
}

enum patch_rc patch_120(uint32_t pid, uint64_t base) {
    static uint8_t old[SITES][10];
    static const uint8_t zero[10];
    uint8_t stub[12];
    struct change c;
    uint32_t i, sleeps = 0, done = 0, odd = SITES;

    if (proc_read(pid, base + YIELD_RVA, stub, sizeof(stub)))
        return P_UNREADABLE;
    /* an import stub: jmp [slot]; push n; jmp */
    if (stub[0] != 0xff || stub[1] != 0x25 || stub[6] != 0x68 || stub[11] != 0xe9)
        return memcmp(stub, zero, sizeof(zero)) ? P_MISMATCH : P_UNREADABLE;
    for (i = 0; i < SITES; i++) {
        c = change_at(i);
        if (proc_read(pid, base + c.rva, old[i], c.len) || !memcmp(old[i], zero, c.len))
            return P_UNREADABLE;
        if (!memcmp(old[i], c.want, c.len))
            done++;
        else if (i < SLEEPS && is_sleep(old[i]))
            sleeps++;
        else if (i < SLEEPS && odd == SITES)
            odd = i;
    }
    if (done == SITES)
        return P_ALREADY;
    if (odd != SITES || done) {
        const uint8_t *o = old[odd != SITES ? odd : 0];
        logmsg("120 Hz: %u sleeps and %u changed places of %u; 0x%x has %02x %02x %02x %02x "
               "%02x %02x %02x %02x %02x %02x", sleeps, done, (unsigned)SLEEPS,
               SLEEP_SITES[odd != SITES ? odd : 0], o[0], o[1], o[2], o[3], o[4], o[5], o[6],
               o[7], o[8], o[9]);
    }
    /* patch.c has checked that this is 1.32, so a few that look different are
     * fine (the patch replaces them all the same); most of them isn't */
    if (done || sleeps < SLEEPS / 2)
        return P_MISMATCH;
    for (i = 0; i < SITES; i++) {
        c = change_at(i);
        if (!write_back(pid, base + c.rva, c.want, c.len))
            continue;
        logmsg("120 Hz: write failed at 0x%x, undoing", c.rva);
        do /* the failed one too: it may be half written */
            write_back(pid, base + change_at(i).rva, old[i], change_at(i).len);
        while (i--);
        return P_FAILED;
    }
    logmsg("120 Hz: %u places changed", (unsigned)SITES);
    return P_ON;
}
