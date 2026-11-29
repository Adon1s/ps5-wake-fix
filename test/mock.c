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
 * For the guard (-DGUARD), a time line on top of SCENARIO=clean:
 *   FAULT_AT=s,s,...  the real fault starts at these seconds: 16 services, SceShellUI and the game suspended,
 *                     nobody signed in; it stays until someone acts
 *   FAULT_SERVICES=n  only the first n of the 16 services are suspended in a fault
 *   BLIP_AT=s         a normal rest: the same processes suspended at this second, resumed by the system
 *                     BLIP_MS later (default 1000)
 *   RUN_FOR=s         the test ends at this second: the pretend console says how many processes are still
 *                     suspended (SceCdlgApp not counted) and the program exits with 0
 *   KILL_SWITCH=1     /data/ps5-wake-fix.disable exists
 *   SECOND=1          another guard (a process called ps5-wake-guard) is already running
 *   SLEEP_AT=s        a REAL sleep, as on builds that really sleep (test6/6a): the services, SceShellUI and the
 *                     game are suspended at this second; 0.5 s later the console sleeps for SLEEP_FOR seconds
 *                     (default 60; the payload is frozen, both clocks jump); after the wake everything stays
 *                     suspended HOLD_AFTER more seconds (default 30: kstuff test6a holds the apps while it
 *                     checks its patch), then the system resumes it all
 *   MONO_SKIPS_SLEEP=1 the monotonic clock does not count the sleep (only the wall clock does)
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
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

#define SELF 143 /* the payload's own pid */
#define MAX_FAULTS 16

static proc g_p[64];
static int g_n;
static long g_ms; /* the pretend clock */
static long g_ui_killed = -1, g_ui_new = -1, g_game_resumed = -1;
static int g_ui_old = -1, g_ui_cur = -1, g_game = -1, g_next_pid = 146;
static long g_login_at = -1; /* when a user is (or will be) signed in; -1 = nobody */
static long g_fault_at[MAX_FAULTS], g_blip_at = -1, g_blip_ms, g_run_for = -1;
static int g_faults, g_fault_done, g_blip_state; /* g_blip_state: 0 waiting, 1 suspended, 2 over */
static int g_svc[16], g_nsvc;                     /* the 16 services a fault suspends */
static long g_sleep_at = -1, g_sleep_for, g_hold_after, g_woke_at = -1, g_slept_ms;
static int g_sleep_state; /* 0 waiting, 1 suspended before the sleep, 2 woke and held, 3 resumed */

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
    add(SELF, "payload.elf", "", 0, RUN);
    if (flag("SECOND")) add(150, "ps5-wake-guard", "", 0, SLEEP);
    g_ui_old = g_ui_cur = 140;
    g_game = 103;
    g_login_at = fault ? -1 : 0;

    for (int i = 0; i < 14; i++) g_svc[g_nsvc++] = 61 + i;
    g_svc[g_nsvc++] = 141;
    g_svc[g_nsvc++] = 142;
    const char *f = getenv("FAULT_AT");
    while (f && *f && g_faults < MAX_FAULTS) {
        g_fault_at[g_faults++] = atol(f) * 1000;
        f = strchr(f, ',');
        if (f) f++;
    }
    g_blip_at = num("BLIP_AT", -1) * 1000;
    g_blip_ms = num("BLIP_MS", 1000);
    g_run_for = num("RUN_FOR", -1) * 1000;
    g_sleep_at = num("SLEEP_AT", -1) * 1000;
    g_sleep_for = num("SLEEP_FOR", 60) * 1000;
    g_hold_after = num("HOLD_AFTER", 30) * 1000;
}

/* Suspend (by the kernel) what a sleep suspends: the services, the home screen app and the game. */
static void suspend_all(int services) {
    int ids[20], n = 0;
    for (int i = 0; i < services && i < g_nsvc; i++) ids[n++] = g_svc[i];
    ids[n++] = g_ui_cur;
    ids[n++] = g_game;
    for (int i = 0; i < n; i++) {
        proc *p = by_pid(ids[i]);
        if (!p) continue;
        p->state = STOP;
        p->by_kernel = 1;
    }
}

static int stopped_count(void) {
    int n = 0;
    for (int i = 0; i < g_n; i++)
        if (g_p[i].alive && g_p[i].state == STOP && strcmp(g_p[i].name, "SceCdlgApp") != 0) n++;
    return n;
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
        int pid = g_next_pid++;
        add(pid, "eboot.bin", "NPXS40087", 0x2007, RUN);
        g_ui_new = g_ms;
        g_ui_cur = pid;
        if (!flag("NO_LOGIN")) g_login_at = g_ms + 5000;
        note("the system starts a new home screen app, pid %d (still called eboot.bin)", pid);
    }
    if (g_ui_new >= 0 && g_ms >= g_ui_new + 500 && (p = by_pid(g_ui_cur)) && strcmp(p->name, "SceShellUI") != 0) {
        strcpy(p->name, "SceShellUI");
        note("pid %d now calls itself SceShellUI", g_ui_cur);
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

    /* The guard's time line. */
    while (g_fault_done < g_faults && g_ms >= g_fault_at[g_fault_done]) {
        g_fault_done++;
        int services = (int) num("FAULT_SERVICES", 16);
        suspend_all(services);
        g_login_at = -1;
        note("FAULT %d: rest, then a wake that resumes nothing: %d services, SceShellUI pid %d and the game "
             "suspended",
             g_fault_done, services, g_ui_cur);
    }
    if (g_blip_at >= 0 && g_blip_state == 0 && g_ms >= g_blip_at) {
        g_blip_state = 1;
        suspend_all(16);
        note("a normal rest begins: services, SceShellUI and the game suspended");
    }
    if (g_blip_state == 1 && g_ms >= g_blip_at + g_blip_ms) {
        g_blip_state = 2;
        for (int i = 0; i < g_n; i++)
            if (g_p[i].alive && g_p[i].state == STOP && g_p[i].by_kernel && strcmp(g_p[i].name, "SceCdlgApp") != 0) {
                g_p[i].state = SLEEP;
                g_p[i].by_kernel = 0;
            }
        note("the normal wake resumed them all");
    }
    if (g_sleep_at >= 0 && g_sleep_state == 0 && g_ms >= g_sleep_at) {
        g_sleep_state = 1;
        suspend_all(16);
        note("rest begins (a build that really sleeps): services, SceShellUI and the game suspended");
    }
    if (g_sleep_state == 2 && g_ms >= g_woke_at + g_hold_after) {
        g_sleep_state = 3;
        for (int i = 0; i < g_n; i++)
            if (g_p[i].alive && g_p[i].state == STOP && g_p[i].by_kernel && strcmp(g_p[i].name, "SceCdlgApp") != 0) {
                g_p[i].state = SLEEP;
                g_p[i].by_kernel = 0;
            }
        note("the system resumes everything after its hold (%ld s after the wake)", g_hold_after / 1000);
    }
    if (g_run_for >= 0 && g_ms >= g_run_for) {
        note("test time is up: %d suspended (SceCdlgApp not counted)", stopped_count());
        fflush(stdout);
        exit(0);
    }
}

int usleep(useconds_t us) {
    g_ms += us / 1000;
    if (g_sleep_state == 1 && g_ms >= g_sleep_at + 500) { /* the payload is frozen through the sleep */
        g_ms += g_sleep_for;
        g_slept_ms += g_sleep_for;
        g_woke_at = g_ms;
        g_sleep_state = 2;
        note("woke after a real sleep of %ld s; the apps stay suspended for now", g_sleep_for / 1000);
    }
    tick();
    return 0;
}

int clock_gettime(clockid_t id, struct timespec *ts) {
    long ms = g_ms;
    if (id == CLOCK_REALTIME) {
        ts->tv_sec = 1795960000 + ms / 1000;
    } else {
        if (flag("MONO_SKIPS_SLEEP")) ms -= g_slept_ms;
        ts->tv_sec = 1000 + ms / 1000; /* not zero at the start, as on a console that has been up a while */
    }
    ts->tv_nsec = ms % 1000 * 1000000;
    return 0;
}

pid_t getpid(void) { return SELF; }

long syscall(long number, ...) {
    va_list ap;
    va_start(ap, number);
    long id = va_arg(ap, long);
    const char *name = va_arg(ap, const char *);
    va_end(ap);
    proc *p = by_pid(SELF);
    if (number != 464 || id != -1 || !p) { /* only SYS_thr_set_name for the whole process */
        errno = ENOSYS;
        return -1;
    }
    strncpy(p->name, name, sizeof p->name - 1);
    note("process %d is now called %s", SELF, p->name);
    return 0;
}

int access(const char *path, int mode) {
    (void) mode;
    if (flag("KILL_SWITCH") && strcmp(path, "/data/ps5-wake-fix.disable") == 0) return 0;
    errno = ENOENT;
    return -1;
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
        strncpy(ki.ki_comm, p->name, sizeof ki.ki_comm - 1);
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
        if (pid == g_ui_cur) {
            g_ui_old = pid;
            g_ui_killed = g_ms;
            g_ui_new = -1;
        } else {
            p->alive = 0;
        }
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
    int in = g_login_at >= 0 && g_ms >= g_login_at;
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
