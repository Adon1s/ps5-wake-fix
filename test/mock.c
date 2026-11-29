/* A pretend console for wake_fix.c, so its steps can be run on a PC (see test/run.sh).
 *
 * It keeps a process table and a clock that only moves when the payload sleeps. The scenario comes from
 * the environment:
 *   SCENARIO=fault    the real fault: the services, SceShellUI and the game suspended; SceCdlgApp too
 *   SCENARIO=healthy  nothing wrong (for the -DSELFTEST build); a user is signed in
 *   SCENARIO=clean    nothing suspended except SceCdlgApp
 *   GAME_DIES=ms      the game crashes this long after its resume (stopped 2 s earlier, as on the console)
 *   GAME_DIES_ON_UI=1 the game disappears when the home screen app is killed
 *   USER_CHECK=bad    the user check always answers an unknown error
 *   NO_LOGIN=1        nobody ever signs in
 *   KILL_FAILS=1      kill(SIGKILL) is refused
 *   NO_RESPAWN=1      the system starts no new home screen app
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include <sys/sysctl.h>
#include <sys/user.h>

enum { IDL = 1, RUN, SLEEP, STOP };

typedef struct {
    int pid, state, alive;
    int by_kernel, by_signal; /* how it was stopped */
    uint32_t app;
    char name[20], title[12];
} proc;

static proc g_p[64];
static int g_n;
static long g_ms; /* the pretend clock */
static long g_ui_killed = -1, g_ui_new = -1, g_game_resumed = -1;
static int g_ui_old = -1, g_game = -1;

static int flag(const char *name) {
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0;
}

static long num(const char *name, long dflt) {
    const char *v = getenv(name);
    return v && *v ? atol(v) : dflt;
}

static proc *add(int pid, const char *name, const char *title, uint32_t app, int state) {
    proc *p = &g_p[g_n++];
    memset(p, 0, sizeof *p);
    p->pid = pid;
    p->state = state;
    p->alive = 1;
    p->app = app;
    p->by_kernel = state == STOP;
    strncpy(p->name, name, sizeof p->name - 1);
    strncpy(p->title, title, sizeof p->title - 1);
    return p;
}

static proc *by_pid(int pid) {
    for (int i = 0; i < g_n; i++)
        if (g_p[i].alive && g_p[i].pid == pid) return &g_p[i];
    return NULL;
}

static void note(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("        (console, %ld.%ld s) ", g_ms / 1000, g_ms % 1000 / 100);
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

__attribute__((constructor)) static void setup(void) {
    const char *s = getenv("SCENARIO");
    int fault = !s || strcmp(s, "fault") == 0;
    int st = fault ? STOP : SLEEP;
    static const char *svc[] = {"SceAvCapture", "SceUpdatePupUtil", "SceGameLiveStreamin", "ScePartyDaemon",
                                "SceMediaCoreServer", "ScePsNowClientDaemo", "SceSpZeroConf", "SceVoiceAndAgent",
                                "SceRedisServer", "SceJSCd", "SceSystemLogger2", "SceVrTrackerDaemon",
                                "SceDiscordDaemon", "webrtc_daemon.self"};
    add(52, "SceSysAvControl.elf", "NPXS40095", 1, SLEEP);
    add(54, "SceSysCore.elf", "NPXS45091", 2, SLEEP);
    add(59, "SceShellCore", "NPXS40082", 6, SLEEP);
    for (int i = 0; i < 14; i++) add(61 + i, svc[i], "NPXS40100", 8 + (uint32_t) i, st);
    add(85, "pldmgr.elf", "", 0, SLEEP);
    add(103, "eboot.bin", "PPSA38500", 0x18, st);
    add(104, "SceCdlgApp", "NPXS40093", 0x19, STOP);
    add(140, "SceShellUI", "NPXS40087", 0x2007, st);
    add(141, "SceRemotePlay", "NPXS40102", 0x2010, st);
    add(142, "SceSocialScreenMgr", "NPXS40101", 0x2009, st);
    add(143, "payload.elf", "", 0, RUN);
    g_ui_old = 140;
    g_game = 103;
}

/* Let the pretend console catch up with the clock. */
static void tick(void) {
    proc *p;
    if (g_ui_killed >= 0 && (p = by_pid(g_ui_old)) && g_ms >= g_ui_killed + 300) {
        p->alive = 0;
        note("SceShellUI pid %d is gone", g_ui_old);
        if (flag("GAME_DIES_ON_UI") && (p = by_pid(g_game))) {
            p->alive = 0;
            note("the game went with it");
        }
    }
    if (g_ui_killed >= 0 && g_ui_new < 0 && !flag("NO_RESPAWN") && g_ms >= g_ui_killed + 1500) {
        add(146, "eboot.bin", "NPXS40087", 0x2007, RUN);
        g_ui_new = g_ms;
        note("the system starts a new home screen app, pid 146 (still called eboot.bin)");
    }
    if (g_ui_new >= 0 && g_ms >= g_ui_new + 500 && (p = by_pid(146)) && strcmp(p->name, "SceShellUI") != 0) {
        strcpy(p->name, "SceShellUI");
        note("pid 146 now calls itself SceShellUI");
    }
    long dies = num("GAME_DIES", -1);
    if (g_game_resumed >= 0 && dies >= 0 && (p = by_pid(g_game))) {
        if (g_ms >= g_game_resumed + dies) {
            p->alive = 0;
            note("the game is closed after its crash");
        } else if (g_ms >= g_game_resumed + dies - 2000 && p->state != STOP) {
            p->state = STOP;
            note("the game crashes");
        }
    }
}

int usleep(useconds_t us) {
    g_ms += us / 1000;
    tick();
    return 0;
}

int sysctl(const int *mib, unsigned n, void *old, size_t *oldlen, const void *newp, size_t newlen) {
    (void) n;
    (void) newp;
    (void) newlen;
    tick();
    if (mib[2] == KERN_PROC_PID) {
        proc *p = by_pid(mib[3]);
        if (!p) {
            errno = ESRCH;
            return -1;
        }
        struct kinfo_proc ki;
        memset(&ki, 0, sizeof ki);
        ki.ki_structsize = sizeof ki;
        ki.ki_pid = p->pid;
        ki.ki_stat = (char) p->state;
        memcpy(old, &ki, sizeof ki);
        *oldlen = sizeof ki;
        return 0;
    }
    size_t need = 0;
    for (int i = 0; i < g_n; i++) need += g_p[i].alive ? sizeof(struct kinfo_proc) : 0;
    if (!old) {
        *oldlen = need;
        return 0;
    }
    struct kinfo_proc *out = old;
    for (int i = g_n - 1; i >= 0; i--) { /* newest first, as the kernel gives them */
        if (!g_p[i].alive) continue;
        memset(out, 0, sizeof *out);
        out->ki_structsize = sizeof *out;
        out->ki_pid = g_p[i].pid;
        out->ki_stat = (char) g_p[i].state;
        strncpy(out->ki_comm, g_p[i].name, sizeof out->ki_comm - 1);
        out++;
    }
    *oldlen = need;
    return 0;
}

int sceKernelGetAppInfo(pid_t pid, void *info) {
    proc *p = by_pid(pid);
    if (!p) return (int) 0x80020003;
    memcpy(info, &p->app, 4);
    memcpy((char *) info + 16, p->title, strlen(p->title));
    return 0;
}

static int resume_process(pid_t pid) {
    proc *p = by_pid(pid);
    if (!p) return (int) 0x80020003;
    if (p->state != STOP || !p->by_kernel) return (int) 0x80020010;
    p->state = SLEEP;
    p->by_kernel = 0;
    if (pid == g_game) {
        g_game_resumed = g_ms;
        note("the game runs again");
    }
    return 0;
}

static int suspend_process(pid_t pid) {
    proc *p = by_pid(pid);
    if (!p) return (int) 0x80020003;
    p->state = STOP;
    p->by_kernel = 1;
    return 0;
}

intptr_t kernel_dynlib_dlsym(pid_t pid, uint32_t handle, const char *symbol) {
    (void) pid;
    if (handle != 0x1) return 0;
    if (strcmp(symbol, "sceKernelResumeProcess") == 0) return (intptr_t) resume_process;
    if (strcmp(symbol, "sceKernelSuspendProcess") == 0) return (intptr_t) suspend_process;
    return 0;
}

int kill(pid_t pid, int sig) {
    proc *p = by_pid(pid);
    if (!p) {
        errno = ESRCH;
        return -1;
    }
    if (sig == SIGKILL) {
        if (flag("KILL_FAILS")) {
            errno = EPERM;
            return -1;
        }
        if (pid == g_ui_old) g_ui_killed = g_ms;
        else p->alive = 0;
    } else if (sig == SIGSTOP) {
        p->state = STOP;
        p->by_signal = 1;
    } else if (sig == SIGCONT && p->by_signal) {
        p->state = SLEEP;
        p->by_signal = 0;
    }
    return 0;
}

int sceLncUtilResumeApp(uint32_t app, uint32_t f) {
    (void) f;
    return app == 0x18 ? (int) 0x80940012 : 0; /* what the console answered for the hung game */
}

int sceUserServiceInitialize(void *params) {
    (void) params;
    return 0;
}

int sceUserServiceGetForegroundUser(int *user) {
    if (flag("USER_CHECK")) return (int) 0x80960002;
    const char *s = getenv("SCENARIO");
    int healthy = s && strcmp(s, "healthy") == 0;
    int in = healthy || (g_ui_new >= 0 && !flag("NO_LOGIN") && g_ms >= g_ui_new + 5000);
    if (!in) return (int) 0x80960009;
    *user = 0x10000001;
    return 0;
}

int sceKernelSendNotificationRequest(int device, void *req, size_t size, int blocking) {
    (void) device;
    (void) size;
    (void) blocking;
    printf("        (on screen) %s\n", (char *) req + 45);
    return 0;
}

int klog_printf(const char *fmt, ...) {
    (void) fmt;
    return 0;
}
