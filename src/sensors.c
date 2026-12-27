/* sensors.c - frames from the display engine's flip counter, and the console's
 * sensors. The flip query is Common FPS for PS5's (porhe911, GPL-3.0); the
 * sensor calls are FloridaPerf's (sensors.inc, after X1NONs/PrefBar, GPL-3.0).
 * No game memory is read. SPDX-License-Identifier: GPL-3.0-or-later */
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

#include "vu.h"

#define DCE_FLIP_STATUS 0x80308217UL

uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* ---------------------------------------------------------------- frames */

static int g_dce = -1;

static int flip_count(uint64_t *count) {
    uint64_t words[64] = {0}; /* the driver may write more than it's known to */
    struct {
        uint64_t selector, mask, output, reserved[3];
    } arg = {0x10000000aULL, 0x8000000000ULL, (uint64_t)(uintptr_t)words, {0}};
    if (g_dce < 0 || ioctl(g_dce, DCE_FLIP_STATUS, &arg))
        return -1;
    *count = words[1];
    return 0;
}

int fps_sample(void) {
    static uint64_t last_count, last_us;
    uint64_t now, frames, us, fps, count;
    if (flip_count(&count))
        return 0;
    now = now_us();
    frames = count - last_count;
    us = now - last_us;
    last_count = count;
    last_us = now;
    if (us < 200000 || us > 5000000 || frames > 1000)
        return 0; /* first reading, or the counter started over */
    fps = (frames * 1000000u + us / 2) / us;
    return fps > 130 ? 0 : (int)fps;
}

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static struct frames g_frames;
static int g_want;

/* catches each flip within a fraction of a millisecond; asleep when the stats
 * are off, and for half of every frame when they're on */
static void *frame_thread(void *arg) {
    uint64_t count, last = 0, now, seen = 0, rest;
    int on = 0, want;
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_mu);
        want = g_want;
        if (!want)
            memset(&g_frames, 0, sizeof(g_frames));
        pthread_mutex_unlock(&g_mu);
        if (!want || flip_count(&count)) {
            on = 0;
            sleep_ms(200);
            continue;
        }
        now = now_us();
        if (on && count == last) {
            usleep(200);
            continue;
        }
        pthread_mutex_lock(&g_mu);
        if (on && count - last <= 1000)
            frames_add(&g_frames, now, (uint32_t)(count - last));
        else
            memset(&g_frames, 0, sizeof(g_frames));
        pthread_mutex_unlock(&g_mu);
        rest = on ? (now - seen) / 2 : 0;
        usleep(rest > 8000 ? 8000 : rest > 200 ? (unsigned)rest : 200);
        on = 1;
        last = count;
        seen = now;
    }
}

/* --------------------------------------------------------------- sensors */

struct thread_time { /* sceKernelGetCpuUsage's entry */
    int32_t state;
    uint32_t tid;
    int64_t user_s, user_ns, sys_s, sys_ns;
};
_Static_assert(sizeof(struct thread_time) == 0x28, "sceKernelGetCpuUsage's entry");
#define THREADS 3072

static int (*f_cpu_temp)(int *);
static int (*f_soc_temp)(int, int *);
static int (*f_fan)(uint16_t *, uint64_t *);
static int (*f_cpu_usage)(struct thread_time *, int32_t *);
static int (*f_thread_name)(uint32_t, char *);
static int (*f_soc_clock)(uint32_t *);
static int (*f_soc_power)(uint32_t *);

/* looked up by name: a firmware without one of them only loses that value */
static void *sym(const char *name) {
    static const char *const libs[] = {"libkernel_sys.sprx", "libkernel.sprx", "libkernel_web.sprx"};
    uint64_t a = 0;
    int i;
    for (i = 0; i < 3 && !a; i++)
        a = proc_sym((uint32_t)getpid(), libs[i], name);
    return (void *)a;
}

/* 100% minus the time the eight cores' idle threads ran since the last call */
static int cpu_percent(void) {
    static struct thread_time t[THREADS];
    static uint32_t idle_tid[8];
    static double idle_was[8], was;
    static unsigned known;
    double idle, busy = 0, now = (double)now_us() / 1e6, dt = now - was;
    unsigned seen = 0;
    int32_t n = THREADS;
    int i, core, cores = 0;

    if (!f_cpu_usage || !f_thread_name || f_cpu_usage(t, &n) || n <= 0)
        return -1;
    n = n > THREADS ? THREADS : n;
    for (i = 0; i < n && known != 0xff; i++) {
        char name[64] = "";
        if (!f_thread_name(t[i].tid, name) && !strncmp(name, "SceIdleCpu", 10) &&
            name[10] >= '0' && name[10] <= '7' && !name[11]) {
            idle_tid[name[10] - '0'] = t[i].tid;
            known |= 1u << (name[10] - '0');
        }
    }
    for (i = 0; i < n; i++)
        for (core = 0; core < 8; core++) {
            if (!(known & 1u << core) || t[i].tid != idle_tid[core])
                continue;
            idle = (double)(t[i].user_s + t[i].sys_s) + (double)(t[i].user_ns + t[i].sys_ns) / 1e9;
            if (dt > 0.2 && dt < 5) {
                double f = (idle - idle_was[core]) / dt;
                busy += 1 - (f < 0 ? 0 : f > 1 ? 1 : f);
                cores++;
            }
            idle_was[core] = idle;
            seen |= 1u << core;
        }
    known = seen;
    was = now;
    return cores ? (int)(busy * 100 / cores + 0.5) : -1;
}

/* the game's direct and flexible memory (nexHEN's reading, GPL-3.0) */
static int game_mb(uint32_t pid) {
    static const char *const names[2] = {"kern.app.dmem_size_pid", "kern.app.fmem_size_pid"};
    uint64_t total = 0, v;
    int i, mib[CTL_MAXNAME + 1];
    for (i = 0; i < 2; i++) {
        size_t len = CTL_MAXNAME, size = sizeof(v);
        if (sysctlnametomib(names[i], mib, &len))
            return -1;
        mib[len] = (int)pid;
        if (sysctl(mib, (unsigned)len + 1, &v, &size, NULL, 0) || size != sizeof(v))
            return -1;
        total += v;
    }
    total >>= 20;
    return total && total < 16384 ? (int)total : -1;
}

static void read_sensors(uint32_t game_pid, struct stats *s) {
    uint32_t clocks[32] = {0}, power[32] = {0}, mw = 0;
    uint16_t duty = 0;
    uint64_t chassis = 0;
    int v = 0, lane;
    s->cpu_c = f_cpu_temp && !f_cpu_temp(&v) && v > 0 && v < 150 ? v : -1;
    s->gpu_c = f_soc_temp && !f_soc_temp(0, &v) && v > 0 && v < 150 ? v : -1;
    s->fan_pct = f_fan && !f_fan(&duty, &chassis) && duty <= 1024 ? (duty * 100 + 512) / 1024 : -1;
    s->gpu_mhz = f_soc_clock && !f_soc_clock(clocks) && clocks[20] >= 100 && clocks[20] <= 5000
                     ? (int)clocks[20] : -1;
    if (f_soc_power && !f_soc_power(power))
        for (lane = 0; lane < 8; lane++)
            mw += power[lane * 3];
    s->power_w = mw && mw < 1000000 ? (int)(mw / 1000) : -1;
    s->cpu_pct = cpu_percent();
    s->mem_mb = game_mb(game_pid);
}

void stats_start(void) {
    pthread_t th;
    g_dce = open("/dev/dce", O_RDWR);
    f_cpu_temp = (int (*)(int *))sym("sceKernelGetCpuTemperature");
    f_soc_temp = (int (*)(int, int *))sym("sceKernelGetSocSensorTemperature");
    f_fan = (int (*)(uint16_t *, uint64_t *))sym("sceKernelGetCurrentFanDuty");
    f_cpu_usage = (int (*)(struct thread_time *, int32_t *))sym("sceKernelGetCpuUsage");
    f_thread_name = (int (*)(uint32_t, char *))sym("sceKernelGetThreadName");
    f_soc_clock = (int (*)(uint32_t *))sym("sceKernelGetSocClock");
    f_soc_power = (int (*)(uint32_t *))sym("sceKernelGetSocPowerConsumption");
    if (g_dce < 0 || pthread_create(&th, NULL, frame_thread, NULL))
        logmsg("stats: no frame times (display engine %d)", g_dce);
}

void stats_want(int on) {
    pthread_mutex_lock(&g_mu);
    g_want = on;
    pthread_mutex_unlock(&g_mu);
}

void stats_get(uint32_t game_pid, struct stats *out) {
    static struct stats kept;
    static uint64_t sensors_at, numbers_at;
    const uint64_t now = now_us();
    struct stats fresh;
    if (now - sensors_at >= 1000000) {
        read_sensors(game_pid, &kept);
        sensors_at = now;
    }
    pthread_mutex_lock(&g_mu);
    frames_view(&g_frames, now_us(), &fresh);
    pthread_mutex_unlock(&g_mu);
    memcpy(kept.bar, fresh.bar, sizeof(kept.bar));
    if (now - numbers_at >= 500000) { /* slow enough to read */
        kept.fps = fresh.fps;
        kept.low1 = fresh.low1;
        kept.ft_x10 = fresh.ft_x10;
        numbers_at = now;
    }
    *out = kept;
}
