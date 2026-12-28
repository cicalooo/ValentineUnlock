/* ValentineUnlock - frame rate and resolution for Red Dead Redemption 2 v1.32
 * (PS4) on a PS5. Stays loaded: patches every launch, and draws a
 * settings menu over the game (R1 + touchpad).
 *
 * The launch itself only gets the small, checked writes in patch.c. The menu
 * and the code in the game (gate.c) wait until the game is drawing.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#include "mem.h"
#include "vu.h"

#define SETTINGS VU_DIR "/settings.txt"
#define LOG VU_DIR "/log.txt"
#define LOCK_PORT 47960     /* armanate's patcher holds it too: never both */
#define PROVEN_SECONDS 45   /* a launch that lives this long has worked */
#define DRAWING_SECONDS 20  /* before the menu and the gate go in */
#define EXTRAS_PROVEN_SECONDS 60 /* after script.c's code went in */
#define UI_PROVEN_SECONDS 120 /* the system UI has run this long with the menu */
#define DEBUGGER_AUTHID 0x4800000000010003ULL

/* overlay/ (C++): 1 once the renderer is in the running SceShellUI */
int overlay_ensure(void);
int overlay_shellui_pid(void);
int overlay_stale(int shellui); /* another version's menu is loaded */

/* shared by the two threads */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static struct settings g_set;
static struct status g_st;
static struct gate g_gate;
static struct script g_script;
static uint32_t g_pid; /* the running game; 0 = none */
static int g_clock = -1; /* script_clock(), once a second */
static int g_menu_ok;  /* a game is drawing: the menu may be used */
static int g_hz_ok;    /* SceShellCore lets RDR2 have 120 Hz */

/* ------------------------------------------------------- log, messages */

void logmsg(const char *fmt, ...) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    char msg[256];
    struct timespec t;
    va_list ap;
    FILE *f;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    clock_gettime(CLOCK_MONOTONIC, &t);
    pthread_mutex_lock(&mu);
    if ((f = fopen(LOG, "a"))) {
        fprintf(f, "[%6ld.%03ld] %s\n", (long)t.tv_sec, t.tv_nsec / 1000000, msg);
        fclose(f);
    }
    pthread_mutex_unlock(&mu);
    klog_printf("[ValentineUnlock] %s\n", msg);
}

struct notify_request {
    char unused[45];
    char message[3075];
};
int sceKernelSendNotificationRequest(int, struct notify_request *, size_t, int);

static void notify(const char *fmt, ...) {
    struct notify_request req;
    va_list ap;
    int n;
    memset(&req, 0, sizeof(req));
    n = snprintf(req.message, sizeof(req.message), "ValentineUnlock: ");
    va_start(ap, fmt);
    vsnprintf(req.message + n, sizeof(req.message) - (size_t)n, fmt, ap);
    va_end(ap);
    logmsg("%s", req.message);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static int udp_bind(uint16_t port) {
    struct sockaddr_in sa;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa))) {
        close(fd);
        return -1;
    }
    return fd;
}

/* call with g_mu held */
static void save(void) {
    if (settings_save(&g_set, SETTINGS))
        logmsg("couldn't save %s", SETTINGS);
}

/* ------------------------------------------------------------ the menu */

static void send_screen(int fd, const struct vu_screen *s) {
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(VU_PORT_SCREEN);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(fd, s, sizeof(*s), 0, (struct sockaddr *)&sa, sizeof(sa));
}

/* call with g_mu held, at least every 100 ms */
static void quicksave(struct menu *m) {
    const enum save_state was = g_st.save;
    const int busy = was == SAVE_ASKED || was == SAVE_WAIT || was == SAVE_BUSY;
    if (m->save && !busy)
        g_st.save = SAVE_ASKED; /* extras() puts the code for it in the game first */
    else if (!m->open && !busy)
        g_st.save = SAVE_NONE; /* the result has been seen */
    m->save = 0;
    if (g_st.save == SAVE_ASKED && g_script.ctl)
        g_st.save = script_save(&g_script);
    else
        g_st.save = script_save_poll(&g_script, g_st.save);
    if (g_st.save != was && g_st.save >= SAVE_DONE)
        logmsg("quicksave: %s", g_st.save == SAVE_DONE ? "done" : g_st.save == SAVE_MISSION
                                    ? "not during missions" : g_st.save == SAVE_REFUSED
                                    ? "the game didn't want to save now" : "failed");
}

static void *menu_thread(void *arg) {
    struct menu m = {0};
    struct vu_screen screen;
    struct stats stats;
    struct vu_pad pad;
    struct timeval tv = {0, 100000};
    const int fd = udp_bind(VU_PORT_PAD);
    int online = 0, blocked = 0, block, usable, shellui = -1, stable = 0, pid, tick = 0;
    int show;
    uint32_t game;
    time_t loaded = 0;
    ssize_t n;
    (void)arg;
    if (fd < 0) {
        notify("the menu can't start: port %d is taken.", VU_PORT_PAD);
        return NULL;
    }
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    for (;;) {
        pthread_mutex_lock(&g_mu);
        usable = g_menu_ok;
        pthread_mutex_unlock(&g_mu);

        /* the system UI gets a new process after rest mode: load it again,
         * once that process has been there for 10 seconds */
        if (!online || ++tick % 50 == 0) {
            pid = overlay_shellui_pid();
            if (pid != shellui) {
                stats_want(0);
                /* the menu went with it: give the game its controller back */
                pthread_mutex_lock(&g_mu);
                gate_block(&g_gate, 0);
                blocked = 0;
                pthread_mutex_unlock(&g_mu);
                if (online && time(NULL) - loaded < UI_PROVEN_SECONDS) {
                    /* it may have been the menu: never crash it in a loop */
                    notify("the system UI restarted, so the menu stays off. The patches "
                           "still work; settings are in %s.", SETTINGS);
                    return NULL;
                }
                shellui = pid;
                stable = online = 0;
            }
        }
        if (!online) {
            memset(&m, 0, sizeof(m));
            sleep_ms(1000);
            if (shellui > 0 && usable && ++stable >= 10) {
                if (overlay_stale(shellui)) {
                    notify("updated. Restart the PS5 once for the new menu; the patches "
                           "work already.");
                    return NULL;
                }
                proc_lock();
                online = overlay_ensure();
                proc_unlock();
                loaded = time(NULL);
                if (online)
                    notify("press R1 + touchpad for the settings.");
                else if (stable == 30)
                    notify("the menu didn't load; the patches still work. Settings "
                           "are in %s.", SETTINGS);
            }
            continue;
        }

        n = recv(fd, &pad, sizeof(pad), 0);
        pthread_mutex_lock(&g_mu);
        if (!usable)
            memset(&m, 0, sizeof(m));
        else if (n == (ssize_t)sizeof(pad) && pad.magic == VU_MAGIC_PAD &&
                 menu_input(&m, pad.buttons, &g_set))
            save();
        quicksave(&m);
        block = menu_blocks_game(&m);
        if (!g_gate.ctl)
            blocked = 0;
        else if (block != blocked && !gate_block(&g_gate, block))
            blocked = block;
        show = usable && g_st.launched && g_set.stats;
        game = g_pid;
        pthread_mutex_unlock(&g_mu);

        stats_want(show);
        if (show)
            stats_get(game, &stats); /* asks the console: not under the lock */
        pthread_mutex_lock(&g_mu);
        stats.clock = g_clock;
        menu_render(&m, &g_set, &g_st, show ? &stats : NULL, &screen);
        pthread_mutex_unlock(&g_mu);
        send_screen(fd, &screen);
    }
}

/* -------------------------------------------------------------- a launch */

static const char *why(enum patch_rc rc) {
    switch (rc) {
    case P_LATE:
        return "RDR2 had already started, restart it";
    case P_MISMATCH:
        return "the game code isn't a clean 1.32";
    default:
        return "the game's memory couldn't be changed";
    }
}

/* the code may still be loading; nothing has been written */
static int again(enum patch_rc rc) {
    return rc == P_MISMATCH || rc == P_UNREADABLE;
}

/* 120 Hz, on top of the 60fps patch: 1 if all of it is in. Without it the game
 * stays at 60 */
static int patch_120hz(const struct game *g, uint64_t base) {
    enum patch_rc rc = P_UNREADABLE;
    int t;
    if (!g_hz_ok) {
        notify("120 Hz isn't ready: 60 FPS this time. Close RDR2 and start it again.");
        return 0;
    }
    /* its loops first, before the game's threads run through them */
    for (t = 0; t < 20 && rc == P_UNREADABLE; t++) {
        if (t)
            sleep_ms(100);
        rc = patch_120(g->pid, base);
    }
    logmsg("120 Hz: loops patched: %d", rc);
    if ((rc == P_ON || rc == P_ALREADY) && hz_install(g->pid, base) > 0)
        return 1;
    notify("120 Hz couldn't be turned on, so it's 60 FPS. The log says why.");
    return 0;
}

/* returns 1 if anything was patched; *hz = 1 with 120 Hz */
static int patch_launch(const struct game *g, const struct settings *s, int was_open,
                        uint64_t *base, int *hz) {
    const struct res_mode *m = &RES_MODES[s->safe == SAFE_OFF ? s->res : RES_DEFAULT];
    enum patch_rc res = !m->w ? P_OFF : was_open ? P_LATE : P_UNREADABLE;
    enum patch_rc fps = s->fps ? P_UNREADABLE : P_OFF;
    char ver[16];
    int t;

    *base = 0;
    *hz = 0;
    game_version(g->title, ver);
    logmsg("RDR2 %s v%s pid %u", g->title, ver[0] ? ver : "?", g->pid);
    if (ver[0] && strncmp(ver, "01.32", 5)) {
        notify("RDR2 %s isn't supported, install update 1.32. Nothing changed.", ver);
        return 0;
    }
    if (s->safe == SAFE_NOTHING) {
        notify("safe mode: RDR2 starts without patches. R1 + touchpad to change it.");
        return 0;
    }
    if (patch_find_base(g->pid, base)) {
        *base = 0;
        notify("this isn't the 1.32 game code. Nothing changed.");
        return 0;
    }
    /* the resolution first: it has to beat the game's own setup */
    for (t = 0; t < 30 && (again(res) || again(fps)); t++) {
        if (t)
            sleep_ms(100);
        if (again(res))
            res = patch_resolution(g->pid, *base, m);
        if (again(fps))
            fps = patch_fps(g->pid, *base);
    }
    logmsg("patched: fps %d, resolution %d (%s)", fps, res, m->key);

    if (s->fps && fps != P_ON && fps != P_ALREADY)
        notify("%s is off: %s.", s->fps == 120 ? "120 Hz" : "60 FPS", why(fps));
    else if (s->fps == 120 && !s->safe && (was_open || (*hz = patch_120hz(g, *base))))
        notify(*hz ? "120 Hz mode is on." : "60 FPS is on. For 120 Hz, restart RDR2.");
    else if (s->fps == 60 || (s->fps && s->safe))
        notify("60 FPS is on.%s", s->safe ? " Safe mode: nothing else is patched." : "");
    if (res != P_OFF && res != P_ON && res != P_ALREADY)
        notify("resolution not changed: %s.", why(res));
    return fps == P_ON || res == P_ON;
}

/* 120 Hz has to be allowed before RDR2 starts, so this runs while no game does.
 * The mark in the settings stops it from being tried again if it takes the
 * console down. */
static void allow_120hz(void) {
    static int tries;
    static uint64_t done_at;
    int want;
    pthread_mutex_lock(&g_mu);
    if (done_at && now_us() - done_at > 10000000) {
        done_at = 0;
        g_set.hz_pending = 0;
        save();
    }
    want = g_set.fps == 120 && g_set.safe == SAFE_OFF && !g_hz_ok && tries < 3;
    if (want) {
        g_set.hz_pending = 1;
        save();
    }
    pthread_mutex_unlock(&g_mu);
    if (!want)
        return;
    tries++;
    g_hz_ok = !shellcore_allow_120();
    done_at = now_us();
    if (!g_hz_ok && tries == 3)
        notify("this console's system software can't be set up for 120 Hz; RDR2 will "
               "run at 60. The log says why.");
}

static int g_early; /* launches in a row that ended right after that code went in */

/* puts the code for the triggers and quicksave in the game, the first time either is
 * asked for. Call with g_mu held; s: what this launch was patched with */
static void extras(const struct game *g, uint64_t base, const struct settings *s, int sec) {
    static int tried, since, on, told; /* in this launch; since: it went in */
    const int allowed = base && s->safe == SAFE_OFF;
    if (sec == 1)
        tried = since = on = told = 0;
    if (allowed && sec >= PROVEN_SECONDS && !tried &&
        (g_set.triggers || g_st.save == SAVE_ASKED)) {
        tried = 1;
        since = sec;
        g_set.extras_pending = 1; /* on disk first, in case the console goes down */
        save();
        if (script_install(&g_script, g->pid, base)) {
            g_set.extras_pending = 0;
            save();
        } else {
            logmsg("script: installed, triggers %s", g_script.state ? "ready" : "not possible");
        }
    }
    if (g_script.state && on != g_set.triggers && !script_triggers(&g_script, g_set.triggers))
        on = g_set.triggers;
    script_report(&g_script);
    if (tried && !told && ((g_set.triggers && !g_script.state) ||
                           (g_st.save == SAVE_ASKED && !g_script.ctl))) {
        told = 1;
        notify("%s work with this game. The log says why.",
               g_script.ctl ? "adaptive triggers don't" : "adaptive triggers and quicksave don't");
    }
    if (g_set.extras_pending && since && sec - since >= EXTRAS_PROVEN_SECONDS) {
        g_set.extras_pending = g_early = 0;
        save();
    }
    if (g_st.save == SAVE_ASKED && !g_script.ctl && (!allowed || tried))
        g_st.save = SAVE_FAILED;
}

static void failed_extras(int *early) {
    if (!g_set.extras_pending) /* nothing to save over an edit made meanwhile */
        return;
    if (extras_failed(&g_set, early))
        notify("RDR2 didn't last a minute with the adaptive triggers, so they are off. "
               "R1 + touchpad to turn them on.");
    save();
}

/* stays with the running game until it closes; hz: 120 Hz is patched in */
static void watch(const struct game *g, uint64_t base, const struct settings *s, int hz) {
    const struct res_mode *m = &RES_MODES[s->safe == SAFE_OFF ? s->res : RES_DEFAULT];
    int sec, fps, fast = 0, slow = 0, fixes = 0, fixed_at = 0;
    int sized = 0, wrong = 0, gate_tried = 0, above = 0;
    uint32_t w = 0, h = 0;
    struct game now;

    for (sec = 1;; sec++) {
        sleep_ms(1000);
        if (!find_game(&now) && now.pid != g->pid)
            return;
        fps = fps_sample();
        if (base && !sized) {
            const int rc = patch_check_size(g->pid, base, m, &w, &h);
            wrong = rc < 0 ? wrong + 1 : 0;
            if (rc > 0 || wrong == 3) {
                sized = 1;
                pthread_mutex_lock(&g_mu);
                g_st.w = w;
                g_st.h = h;
                pthread_mutex_unlock(&g_mu);
                logmsg("rendering %ux%u%s", w, h, rc > 0 ? "" : ", not what was asked for");
                if (rc < 0)
                    notify("the resolution didn't take effect (rendering %ux%u).", w, h);
            }
        }
        pthread_mutex_lock(&g_mu);
        g_st.fps = fps;
        g_clock = script_clock(g->pid, base);
        if (sec >= DRAWING_SECONDS && (fps > 0 || sec >= PROVEN_SECONDS)) {
            if (base && !gate_tried) {
                gate_tried = 1;
                if (gate_install(&g_gate, g->pid, base))
                    logmsg("the game will also react to buttons pressed in the menu");
            }
            g_menu_ok = 1;
        }
        if (sec == PROVEN_SECONDS && g_set.pending) {
            g_set.pending = 0;
            save();
            logmsg("launch proven after %d s", sec);
        }
        extras(g, base, s, sec);
        /* a tool forced the game to 120 Hz, where "every refresh" is more
         * than 60: hold every frame for two refreshes */
        fast = fps > 63 ? fast + 1 : 0;
        if (hz && fast == 3 && !above) {
            above = 1;
            logmsg("%d fps: the 120 Hz output is on", fps);
        }
        if (hz && sec == 180 && !above)
            notify("RDR2 hasn't gone above 60 FPS yet. If it never does, the TV or the "
                   "PS5 didn't give it a 120 Hz output.");
        if (!hz && fast >= 3 && s->fps && s->safe != SAFE_NOTHING && g_gate.ctl && fixes < 5) {
            logmsg("%d fps: a 120 Hz output, holding frames for two refreshes", fps);
            gate_hold(&g_gate, 2);
            fast = slow = 0;
            fixes++;
            fixed_at = sec;
        }
        /* if that halved it to 30 instead, the output wasn't 120 Hz: undo */
        if (fixed_at && sec - fixed_at <= 6 && fps > 0 && fps < 40 && ++slow == 3) {
            logmsg("%d fps after that: back to one refresh", fps);
            gate_hold(&g_gate, 1);
            fixes = 5;
        }
        if (sec % 60 == 0)
            logmsg("%d fps", fps);
        pthread_mutex_unlock(&g_mu);
    }
}

static void failed_launch(void) {
    if (!g_set.pending)
        return;
    if (guard_failed(&g_set))
        notify("RDR2 closed while starting. Next time: %s. R1 + touchpad > Safe mode "
               "to change it.",
               g_set.safe == SAFE_FPS_ONLY ? "60 FPS only" : "no patches");
    save();
}

int main(void) {
    struct game g;
    struct settings s;
    pthread_t th;
    uint64_t base;
    uint32_t other = 0;
    int first = 1, hz;
    uint8_t caps[16];

    syscall(SYS_thr_set_name, -1, "ValentineUnlock.elf"); /* PLDMGR's list */
    if (udp_bind(LOCK_PORT) < 0) { /* kept open: the lock */
        notify("already running, or another RDR2 patcher is. This copy stops.");
        return 1;
    }
    mkdir(VU_DIR, 0777);
    rename(LOG, VU_DIR "/log.old.txt"); /* what happened before a crash */
    logmsg("ValentineUnlock %s, firmware %x", VU_VERSION, kernel_get_fw_version() >> 16);

    /* our own rights only: reading the display engine, loading the menu */
    memset(caps, 0xff, sizeof(caps));
    kernel_set_ucred_authid(getpid(), DEBUGGER_AUTHID);
    kernel_set_ucred_caps(getpid(), caps);

    settings_load(&g_set, SETTINGS);
    if (g_set.hz_pending) { /* the console went down while it was allowed */
        g_set.hz_pending = 0;
        if (g_set.fps == 120)
            g_set.fps = 60;
        notify("the PS5 stopped while 120 Hz was being set up, so it's back to 60 FPS.");
    }
    failed_launch(); /* only if the console went down during the last one */
    failed_extras(NULL);
    save();
    stats_start();
    if (pthread_create(&th, NULL, menu_thread, NULL))
        notify("the menu couldn't start; edit %s instead.", SETTINGS);
    notify("ready. Start RDR2 whenever you like.");

    for (;; first = 0) {
        if (find_game(&g) || !g.pid || g.pid == other) {
            if (!g.pid) {
                other = 0;
                allow_120hz();
            }
            sleep_ms(50); /* the game sets its resolution about 1 s in */
            continue;
        }
        pthread_mutex_lock(&g_mu);
        if (!settings_load(&s, SETTINGS)) /* it may have been edited over FTP */
            g_set = s;
        s = g_set;
        pthread_mutex_unlock(&g_mu);
        if (!g.rdr2 && !s.menu_any_game) {
            other = g.pid; /* not ours: left alone until it closes */
            continue;
        }

        base = 0;
        hz = 0;
        if (g.rdr2) {
            /* on disk before the first write, in case the console goes down */
            pthread_mutex_lock(&g_mu);
            g_set.pending = s.safe != SAFE_NOTHING && !first;
            g_set.hz_pending = 0;
            save();
            pthread_mutex_unlock(&g_mu);
            if (!patch_launch(&g, &s, first, &base, &hz)) {
                pthread_mutex_lock(&g_mu);
                g_set.pending = 0;
                save();
                pthread_mutex_unlock(&g_mu);
            }
        }
        pthread_mutex_lock(&g_mu);
        g_st.active = s;
        g_st.launched = g.rdr2;
        g_pid = g.pid;
        pthread_mutex_unlock(&g_mu);

        watch(&g, base, &s, hz);

        pthread_mutex_lock(&g_mu);
        memset(&g_st, 0, sizeof(g_st));
        memset(&g_gate, 0, sizeof(g_gate));
        memset(&g_script, 0, sizeof(g_script));
        g_menu_ok = 0;
        g_pid = 0;
        logmsg("%s closed", g.title);
        failed_launch();
        failed_extras(&g_early);
        pthread_mutex_unlock(&g_mu);
    }
}
