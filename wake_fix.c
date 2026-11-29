/* ps5-wake-fix: bring a PS5 back after a wake that left everything suspended.
 *
 * Copyright (C) 2026 Steven Yates
 *
 * The fault (seen on a PS5 Slim, firmware 12.40, kstuff 1.15): the console goes to rest mode with a game open.
 * At the sleep the system suspends its background services, the home screen app and the game. At the wake it
 * logs "forceResumeAllApps()" but resumes none of them: they stay in state STOP. The screen is black.
 *
 * What this payload does, in three steps:
 *   1. System services (title NPXS...): sceKernelResumeProcess(pid), the kernel call the system itself uses,
 *      then kill(pid, SIGCONT) if that did not lift it.
 *   2. The home screen app (SceShellUI), when it is suspended: it is replaced, not resumed. The payload kills
 *      it; the system starts a new one, which signs the user in. The payload waits for that.
 *   3. The open game or app, last: sceLncUtilResumeApp(app id), the system's own way, then the two calls of
 *      step 1. The payload then watches it for 60 seconds and logs whether it is still there.
 *   SceCdlgApp (a game's dialog helper) is left alone: the system keeps it suspended on a healthy console.
 * With nothing suspended it does nothing.
 *
 * Why step 2 comes before step 3: version 0.2 resumed everything at once. The picture came back, but nobody
 * was signed in, and the game crashed 28 seconds after its resume. With 0.3 the system resumed the game by
 * itself once the new home screen app had signed the user in, and the game kept running (one test).
 *
 * It reports to the kernel log (klogsrv), to /data/ps5-wake-fix.log and with a notification on the screen.
 *
 * Other builds of this file:
 *   -DSELFTEST         a rehearsal for a healthy console: it suspends one harmless service (SceDiscordDaemon)
 *                      twice, first with the kernel call the system uses and then with SIGSTOP, and brings it
 *                      back each time with the code above. It also asks the system whether a user is signed
 *                      in. It does not touch the home screen app.
 *   -DRESUSPEND_CDLG   one-off repair: puts a running SceCdlgApp back to suspended. Version 0.1's self-test
 *                      resumed it by mistake.
 *   -DGUARD            version 0.4, the guard: stays resident and runs the fix above by itself when the fault
 *                      is there. Every 2 s it looks at the processes; when SceShellUI and at least 8 services
 *                      (NPXS...) have been suspended for 20 s in a row (11 looks), it repairs. At most one repair
 *                      per 5 minutes; after 3 repairs within 30 minutes it stops ("guard paused": load it again
 *                      to restart it). With /data/ps5-wake-fix.disable present it only logs. It names itself
 *                      ps5-wake-guard and ends at once when a process with that name already runs. Its log is
 *                      /data/ps5-wake-guard.log. The one-shot and self-test builds stay version 0.3, unchanged.
 *                      0.4.1: when two looks are 10 s or more apart, the console really slept (the guard was
 *                      frozen with everything else). That is not the fault the guard is for: on builds that
 *                      really sleep, the system (and kstuff test6/6a, which holds every app while it checks its
 *                      patch, 20 s and more) resumes things itself. The guard then stands down until the
 *                      suspended state has cleared, and repairs nothing for that wake. 0.4.0 "repaired" such a
 *                      wake on test6a and the home screen app crashed 10 times; the console restarted itself.
 *   -DGUARD -DDRY_RUN  the same watch, but it only logs "would repair now" with the list of suspended processes.
 *
 * What the console showed: sceKernelResumeProcess lifts the system's suspension; it answers 0x80020010 for a
 * SIGSTOP, which SIGCONT lifts; sceLncUtilResumeApp does nothing for services; for a hung game it starts the
 * system's resume, which fails (0x80940012) while nobody is signed in; the title ID sits 16 bytes into the app
 * info on 12.40; a new home screen app signs the user in about 4 to 5 seconds after it starts.
 *
 * Build: prospero-clang -Wall -Werror -O2 -o ps5-wake-fix.elf wake_fix.c -lSceSystemService -lSceUserService
 *        the guard: add -DGUARD (ps5-wake-guard.elf), or -DGUARD -DDRY_RUN (ps5-wake-guard-dryrun.elf)
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
 * Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version. It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details (LICENSE).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#if defined(GUARD) && (defined(SELFTEST) || defined(RESUSPEND_CDLG))
#error "GUARD is its own build: not with SELFTEST or RESUSPEND_CDLG"
#endif
#if defined(DRY_RUN) && !defined(GUARD)
#error "DRY_RUN goes with GUARD"
#endif

#ifdef GUARD
#include <sys/syscall.h>
#define VERSION "0.4.1"
#define LOG_FILE "/data/ps5-wake-guard.log"
#define TAG "[wake-guard] "
#else
#define VERSION "0.3"
#define LOG_FILE "/data/ps5-wake-fix.log"
#define TAG "[wake-fix] "
#endif
#define MAX_PROCS 512
#define STATE_STOP 4 /* SSTOP in <sys/proc.h> */
#define STATE_ZOMBIE 5
#define DIALOG_HELPER "SceCdlgApp"
#define HOME_APP "SceShellUI"
#define NOT_LOGGED_IN 0x80960009u /* SCE_USER_SERVICE_ERROR_NOT_LOGGED_IN */
#define WATCH_SECONDS 60

/* What sceKernelGetAppInfo fills in: the app id first, the title ID further in (see title_of). */
typedef struct {
    uint32_t app_id;
    uint8_t rest[252];
} app_info_t;

typedef struct {
    char useless[45];
    char message[3075];
} notify_request_t;

int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
int sceKernelSendNotificationRequest(int device, notify_request_t *req, size_t size, int blocking);
int sceLncUtilResumeApp(uint32_t app_id, uint32_t flag);
int sceUserServiceInitialize(void *params);
int sceUserServiceGetForegroundUser(int *user_id);

typedef struct {
    pid_t pid;
    int state;
    uint32_t app_id;
    char title[12];
    char name[24];
} proc_row;

static int g_file = -1;
/* The kernel's own suspend and resume calls. Only some libkernel builds export them: looked up at run time. */
static int (*g_resume_process)(pid_t pid);
static int (*g_suspend_process)(pid_t pid);

static void say(const char *fmt, ...) {
    char line[512];
    int n = snprintf(line, sizeof line, TAG);
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof line - (size_t) n - 2, fmt, ap);
    va_end(ap);
    if (n > (int) sizeof line - 2) n = (int) sizeof line - 2;
    line[n++] = '\n';
    line[n] = 0;
    fputs(line, stdout);
    fflush(stdout);
    klog_printf("%s", line);
    if (g_file >= 0) (void) !write(g_file, line, (size_t) n);
}

static void notify(const char *fmt, ...) {
    notify_request_t req;
    memset(&req, 0, sizeof req);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(req.message, sizeof req.message, fmt, ap);
    va_end(ap);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}

static const char *state_name(int s) {
    static const char *names[] = {"?", "IDL", "RUN", "SLEEP", "STOP", "ZOMB", "WAIT", "LOCK"};
    return (s >= 0 && s < 8) ? names[s] : "gone";
}

/* The title ID (4 capitals + 5 digits, as in NPXS40087) from the app info. Its place differs between
 * firmwares: 16 bytes in on 12.40, 20 in the SDK's sample. */
static void title_of(const app_info_t *info, char *out) {
    static const int places[] = {16, 20, 12, 24};
    const uint8_t *raw = (const uint8_t *) info;
    out[0] = 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t *t = raw + places[i];
        int ok = 1;
        for (int k = 0; k < 4; k++) ok &= t[k] >= 'A' && t[k] <= 'Z';
        for (int k = 4; k < 9; k++) ok &= t[k] >= '0' && t[k] <= '9';
        if (ok) {
            memcpy(out, t, 9);
            out[9] = 0;
            return;
        }
    }
}

/* Every process, newest first as the kernel gives them. Returns the count, or -1. */
static int snapshot(proc_row *rows, int max) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0) return -1;
    len += len / 4 + 4096; /* room for processes that start meanwhile */
    uint8_t *buf = malloc(len);
    if (!buf) return -1;
    if (sysctl(mib, 4, buf, &len, NULL, 0) != 0) {
        free(buf);
        return -1;
    }
    int count = 0;
    for (uint8_t *p = buf; p + sizeof(int) <= buf + len && count < max;) {
        struct kinfo_proc *ki = (struct kinfo_proc *) p;
        int size = ki->ki_structsize;
        if (size <= 0 || p + size > buf + len) break;
        proc_row *r = &rows[count++];
        memset(r, 0, sizeof *r);
        r->pid = ki->ki_pid;
        r->state = ki->ki_stat;
        strncpy(r->name, ki->ki_comm, sizeof r->name - 1);
        app_info_t info;
        memset(&info, 0, sizeof info);
        if (r->pid > 0 && sceKernelGetAppInfo(r->pid, &info) == 0) {
            r->app_id = info.app_id;
            title_of(&info, r->title);
        }
        p += size;
    }
    free(buf);
    return count;
}

/* The state of one process now, or -1 when it is gone. */
static int state_of(pid_t pid) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
    uint8_t buf[4096];
    size_t len = sizeof buf;
    if (sysctl(mib, 4, buf, &len, NULL, 0) != 0 || len < sizeof(int)) return -1;
    return ((struct kinfo_proc *) buf)->ki_stat;
}

/* The newest process with this name, other than not_pid (-1 = any). Returns 1 when there is one. */
static int find(const char *name, pid_t not_pid, proc_row *out) {
    static proc_row rows[MAX_PROCS];
    int n = snapshot(rows, MAX_PROCS);
    for (int i = 0; i < n; i++)
        if (rows[i].pid != not_pid && rows[i].state != STATE_ZOMBIE && strcmp(rows[i].name, name) == 0) {
            *out = rows[i];
            return 1;
        }
    return 0;
}

#ifndef RESUSPEND_CDLG
static int wait_not_stopped(pid_t pid, int ms) {
    for (int waited = 0;; waited += 50) {
        if (state_of(pid) != STATE_STOP) return 1;
        if (waited >= ms) return 0;
        usleep(50 * 1000);
    }
}
#endif

#if defined(SELFTEST) || defined(RESUSPEND_CDLG)
static int wait_stopped(pid_t pid, int ms) {
    for (int waited = 0;; waited += 50) {
        if (state_of(pid) == STATE_STOP) return 1;
        if (waited >= ms) return 0;
        usleep(50 * 1000);
    }
}
#endif

#ifndef RESUSPEND_CDLG
/* What one run did. */
typedef struct {
    int found;      /* processes that were suspended and are ours to handle; -1 = could not list */
    int left;       /* of those, how many are still suspended */
    int home;       /* the home screen app: 0 was not suspended, 1 replaced, 2 resumed instead, -1 neither worked */
    int game;       /* a game or app was resumed: 0 none, 1 yes, -1 it was gone before its turn */
    int game_alive; /* it was still running when the watch ended */
} outcome;

static int is_system(const proc_row *r) { return strncmp(r->title, "NPXS", 4) == 0; }

/* The step a suspended process belongs to: 0 system services, 1 the home screen app, 2 games and everything
 * else; -1 = leave alone. */
static int rank(const proc_row *r) {
    if (strcmp(r->name, DIALOG_HELPER) == 0) return -1;
    if (strcmp(r->name, HOME_APP) == 0) return 1;
    return is_system(r) ? 0 : 2;
}

/* Resume one stopped process. Returns 1 when it is no longer stopped. */
static int resume(const proc_row *r) {
    if (state_of(r->pid) != STATE_STOP) {
        say("  %-22s pid %-4d already resumed", r->name, (int) r->pid);
        return 1;
    }
    if (!is_system(r) && r->app_id != 0 && r->app_id != 0xffffffffu) {
        int rc = sceLncUtilResumeApp(r->app_id, 0);
        int ok = wait_not_stopped(r->pid, rc == 0 ? 3000 : 200);
        say("  %-22s pid %-4d app 0x%08x: sceLncUtilResumeApp -> 0x%08x, now %s", r->name, (int) r->pid,
            r->app_id, (unsigned) rc, state_name(state_of(r->pid)));
        if (ok) return 1;
    }
    if (g_resume_process) {
        int rc = g_resume_process(r->pid);
        int ok = wait_not_stopped(r->pid, 500);
        say("  %-22s pid %-4d: sceKernelResumeProcess -> 0x%08x, now %s", r->name, (int) r->pid, (unsigned) rc,
            state_name(state_of(r->pid)));
        if (ok) return 1;
    }
    int rc = kill(r->pid, SIGCONT);
    int ok = wait_not_stopped(r->pid, 500);
    say("  %-22s pid %-4d: SIGCONT -> %d (errno %d), now %s", r->name, (int) r->pid, rc, rc ? errno : 0,
        state_name(state_of(r->pid)));
    return ok;
}

/* Is a user signed in? 1 = yes, 0 = no, -1 = the system gave no clear answer. *code gets its answer. */
static int signed_in(int *code) {
    static int started;
    if (!started) {
        started = 1;
        int rc = sceUserServiceInitialize(NULL);
        say("  user service: initialize -> 0x%08x", (unsigned) rc);
    }
    int user = -1;
    int rc = sceUserServiceGetForegroundUser(&user);
    if (code) *code = rc;
    if (rc == 0) return user != -1 && user != 0;
    return (unsigned) rc == NOT_LOGGED_IN ? 0 : -1;
}

/* Replace the suspended home screen app: kill it, wait for the system's new one, wait for the sign-in.
 * Returns 1 when a new one is running. Measured on 12.40: a new one signs the user in 5.0 s after it starts. */
static int restart_home_app(const proc_row *old) {
    int rc = kill(old->pid, SIGKILL);
    say("  %-22s pid %-4d: kill -> %d (errno %d)", old->name, (int) old->pid, rc, rc ? errno : 0);
    if (rc != 0) return 0;
    int ms = 0, state;
    while ((state = state_of(old->pid)) != -1 && state != STATE_ZOMBIE && ms < 10000) {
        usleep(100 * 1000);
        ms += 100;
    }
    if (state != -1 && state != STATE_ZOMBIE) {
        say("  %-22s pid %-4d is still there after 10 s (%s)", old->name, (int) old->pid, state_name(state));
        return 0;
    }
    proc_row fresh;
    int found = 0;
    for (ms = 0; ms < 30000 && !(found = find(HOME_APP, old->pid, &fresh)); ms += 250) usleep(250 * 1000);
    if (!found) {
        say("  no new %s within 30 s", HOME_APP);
        return 0;
    }
    say("  the system started a new %s: pid %d, after %d.%d s", HOME_APP, (int) fresh.pid, ms / 1000,
        ms % 1000 / 100);

    /* Wait for the sign-in: up to 90 s when the system says nobody is signed in, 12 s when it says nothing
     * clear. Never less than 5 s, the time a new home screen app needed. */
    int code = 0, s;
    for (ms = 0;; ms += 250) {
        s = signed_in(&code);
        if (s == 1 || (s < 0 && ms >= 12000) || (s == 0 && ms >= 90000)) break;
        if (s == 0 && ms == 15000) {
            say("  nobody is signed in yet; waiting up to 90 s (sign in at the console)");
            notify("ps5-wake-fix: sign in to continue");
        }
        usleep(250 * 1000);
    }
    if (s == 1)
        say("  a user is signed in, %d.%d s after the new %s appeared", ms / 1000, ms % 1000 / 100, HOME_APP);
    else if (s == 0)
        say("  still nobody signed in after 90 s (user check -> 0x%08x); going on", (unsigned) code);
    else
        say("  no clear answer about the sign-in (user check -> 0x%08x); waited 12 s", (unsigned) code);
    if (ms < 5000) usleep((useconds_t) (5000 - ms) * 1000);
    usleep(3000 * 1000); /* let the home screen come up */
    return 1;
}

/* Watch a resumed game. Returns 1 when it is still there and not stopped at the end. */
static int watch(const proc_row *r, int seconds) {
    int last = state_of(r->pid);
    for (int s = 1; s <= seconds; s++) {
        usleep(1000 * 1000);
        int now = state_of(r->pid);
        if (now == -1) {
            say("  %-22s pid %-4d: gone after %d s", r->name, (int) r->pid, s);
            return 0;
        }
        if ((now == STATE_STOP) != (last == STATE_STOP))
            say("  %-22s pid %-4d: %s after %d s", r->name, (int) r->pid,
                now == STATE_STOP ? "stopped again" : "running again", s);
        else if (s % 10 == 0)
            say("  %-22s pid %-4d: still there after %d s (%s)", r->name, (int) r->pid, s, state_name(now));
        last = now;
    }
    return last != STATE_STOP;
}

/* The whole fix: services, then the home screen app, then the game. */
static outcome fix(void) {
    static proc_row rows[MAX_PROCS];
    outcome o = {0, 0, 0, 0, 0};
    int n = snapshot(rows, MAX_PROCS);
    if (n < 0) {
        say("cannot list processes (errno %d)", errno);
        o.found = -1;
        return o;
    }
    int skipped = 0, count[3] = {0, 0, 0};
    for (int i = 0; i < n; i++) {
        if (rows[i].state != STATE_STOP) continue;
        int k = rank(&rows[i]);
        if (k < 0) skipped++;
        else count[k]++;
    }
    o.found = count[0] + count[1] + count[2];
    say("%d processes, %d suspended to handle (%d services, %d home screen app, %d game or app), %d left alone", n,
        o.found, count[0], count[1], count[2], skipped);
    for (int i = 0; i < n; i++)
        if (rows[i].state == STATE_STOP)
            say("  %s %-22s pid %-4d app 0x%08x %s", rank(&rows[i]) < 0 ? "left alone:" : "suspended: ",
                rows[i].name, (int) rows[i].pid, rows[i].app_id, rows[i].title);
    if (!o.found) return o;

    say("step 1: system services (%d)", count[0]);
    for (int i = n - 1; i >= 0; i--) /* oldest first */
        if (rows[i].state == STATE_STOP && rank(&rows[i]) == 0) o.left += !resume(&rows[i]);

    if (!count[1]) say("step 2: the home screen app is not suspended; left alone");
    for (int i = n - 1; i >= 0; i--) {
        if (rows[i].state != STATE_STOP || rank(&rows[i]) != 1) continue;
        say("step 2: the home screen app is replaced");
        if (restart_home_app(&rows[i])) {
            o.home = 1;
        } else if (state_of(rows[i].pid) == STATE_STOP) {
            say("  it could not be replaced; resuming it instead");
            int ok = resume(&rows[i]);
            o.home = ok ? 2 : -1;
            o.left += !ok;
        } else {
            o.home = -1;
        }
    }

    if (!count[2]) say("step 3: no game or app is suspended");
    for (int i = n - 1; i >= 0; i--) {
        if (rows[i].state != STATE_STOP || rank(&rows[i]) != 2) continue;
        say("step 3: the open game or app");
        if (state_of(rows[i].pid) == -1) {
            say("  %-22s pid %-4d is gone: it did not survive step 2", rows[i].name, (int) rows[i].pid);
            if (!o.game) o.game = -1;
            continue;
        }
        int ok = resume(&rows[i]);
        o.left += !ok;
        if (ok && o.game <= 0) {
            o.game = 1;
            say("  watching it for %d s", WATCH_SECONDS);
            o.game_alive = watch(&rows[i], WATCH_SECONDS);
        }
    }
    return o;
}
#endif

#ifdef SELFTEST
static int selftest(void) {
    const char *target = "SceDiscordDaemon";
    proc_row r, dialog, home;
    int fails = 0;
    if (!find(target, -1, &r)) {
        say("selftest: %s is not running, nothing tested", target);
        return 1;
    }
    int has_dialog = find(DIALOG_HELPER, -1, &dialog);
    int has_home = find(HOME_APP, -1, &home);
    say("selftest: %s pid %d app 0x%08x %s, state %s", target, (int) r.pid, r.app_id, r.title,
        state_name(r.state));
    if (has_dialog)
        say("selftest: %s pid %d is %s before", DIALOG_HELPER, (int) dialog.pid, state_name(dialog.state));
    if (has_home) say("selftest: %s pid %d is %s before", HOME_APP, (int) home.pid, state_name(home.state));

    int code = 0, s = signed_in(&code);
    say("selftest: user check -> 0x%08x: %s", (unsigned) code,
        s == 1 ? "a user is signed in" : s == 0 ? "nobody is signed in" : "no clear answer");
    if (s != 1) {
        say("selftest: expected a signed-in user; the payload would fall back to fixed waits");
        fails++;
    }

    if (!g_suspend_process) {
        say("selftest round 1: sceKernelSuspendProcess not found, round skipped");
        fails++;
    } else {
        int rc = g_suspend_process(r.pid);
        int ok = wait_stopped(r.pid, 3000);
        say("selftest round 1: sceKernelSuspendProcess -> 0x%08x, now %s", (unsigned) rc,
            state_name(state_of(r.pid)));
        if (!ok) {
            say("selftest round 1: it did not stop");
            fails++;
        }
        outcome o = fix();
        say("selftest round 1: %d to handle, %d still stopped", o.found, o.left);
        fails += o.left != 0 || o.found != 1;
    }

    int rc = kill(r.pid, SIGSTOP);
    int ok = wait_stopped(r.pid, 3000);
    say("selftest round 2: SIGSTOP -> %d, now %s", rc, state_name(state_of(r.pid)));
    if (!ok) {
        say("selftest round 2: SIGSTOP did not stop it");
        fails++;
    }
    outcome o = fix();
    say("selftest round 2: %d to handle, %d still stopped", o.found, o.left);
    fails += o.left != 0 || o.found != 1;

    if (has_dialog) {
        int after = state_of(dialog.pid);
        say("selftest: %s pid %d is %s after%s", DIALOG_HELPER, (int) dialog.pid, state_name(after),
            after == dialog.state ? " (unchanged)" : " (CHANGED)");
        fails += (after == STATE_STOP) != (dialog.state == STATE_STOP);
    }
    if (has_home) {
        proc_row now;
        int same = find(HOME_APP, -1, &now) && now.pid == home.pid;
        say("selftest: %s is %s", HOME_APP, same ? "the same process as before (untouched)" : "NOT the same process");
        fails += !same;
    }
    say("selftest: %s ends in state %s; %s", target, state_name(state_of(r.pid)), fails ? "FAILED" : "PASSED");
    notify("ps5-wake-fix " VERSION " selftest %s", fails ? "FAILED" : "PASSED");
    return fails;
}
#endif

#ifdef RESUSPEND_CDLG
static int resuspend_dialog(void) {
    proc_row r;
    if (!find(DIALOG_HELPER, -1, &r)) {
        say("resuspend: %s is not running, nothing to do", DIALOG_HELPER);
        return 0;
    }
    say("resuspend: %s pid %d app 0x%08x %s, state %s", DIALOG_HELPER, (int) r.pid, r.app_id, r.title,
        state_name(r.state));
    if (r.state == STATE_STOP) {
        say("resuspend: it is already suspended, nothing to do");
        return 0;
    }
    if (!g_suspend_process) {
        say("resuspend: sceKernelSuspendProcess not found, nothing done");
        return 1;
    }
    int rc = g_suspend_process(r.pid);
    int ok = wait_stopped(r.pid, 3000);
    say("resuspend: sceKernelSuspendProcess -> 0x%08x, now %s", (unsigned) rc, state_name(state_of(r.pid)));
    notify("ps5-wake-fix: dialog helper %s", ok ? "suspended again" : "NOT suspended");
    return !ok;
}
#endif

#ifdef GUARD
#define GUARD_NAME "ps5-wake-guard" /* the process name it gives itself, for the single-instance check */
#define POLL_MS 2000
#define DEBOUNCE_LOOKS 11 /* 11 looks 2 s apart: the fault seen for 20 s in a row */
#define MIN_SERVICES 8    /* the real fault had 16 */
#define COOLDOWN_S 300
#define PAUSE_AFTER 3
#define PAUSE_WINDOW_S 1800
#define KILL_SWITCH "/data/ps5-wake-fix.disable"
#define SLEEP_GAP_S 10    /* two looks this far apart: the console really slept */
#define STUCK_NOTE_S 300  /* after a real sleep, say so once if things are still suspended this long after */
#ifdef DRY_RUN
#define MODE " DRY_RUN"
#else
#define MODE ""
#endif

/* Seconds on a clock that only moves forward. Only the cooldown and the pause use it; the 20 s debounce
 * counts looks instead, so a clock that jumps over a real sleep cannot shorten it. */
static long clock_s(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) return (long) ts.tv_sec;
    return (long) time(NULL);
}

/* Wall-clock seconds. With clock_s, it tells a real sleep apart: whichever clock moves through the sleep. */
static long wall_s(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0) return (long) ts.tv_sec;
    return (long) time(NULL);
}

/* One look at the console. Returns 1 in the fault (SceShellUI and at least MIN_SERVICES services suspended),
 * 0 when not, -1 when the processes cannot be listed. With print, it logs every suspended process. */
static int fault_now(int print, int *home, int *services) {
    static proc_row rows[MAX_PROCS];
    int n = snapshot(rows, MAX_PROCS);
    *home = *services = 0;
    if (n < 0) return -1;
    for (int i = 0; i < n; i++) {
        if (rows[i].state != STATE_STOP) continue;
        if (strcmp(rows[i].name, HOME_APP) == 0) (*home)++;
        else if (rank(&rows[i]) == 0) (*services)++;
        if (print)
            say("  suspended: %-22s pid %-4d app 0x%08x %s", rows[i].name, (int) rows[i].pid, rows[i].app_id,
                rows[i].title);
    }
    return *home > 0 && *services >= MIN_SERVICES;
}

/* Another running guard (the real one or the dry run: both use GUARD_NAME), or 0. */
static pid_t other_guard(void) {
    static proc_row rows[MAX_PROCS];
    int n = snapshot(rows, MAX_PROCS);
    pid_t me = getpid();
    for (int i = 0; i < n; i++)
        if (rows[i].pid != me && rows[i].state != STATE_ZOMBIE && strcmp(rows[i].name, GUARD_NAME) == 0)
            return rows[i].pid;
    return 0;
}

/* Runs until paused (returns 2) or until it finds another guard (returns 1). */
static int guard(void) {
    pid_t other = other_guard();
    if (other > 0) {
        say("another guard is already running (pid %d); this one ends", (int) other);
        return 1;
    }
    int rc = (int) syscall(SYS_thr_set_name, (long) -1, GUARD_NAME);
    say("process name %s (thr_set_name -> %d)", GUARD_NAME, rc);
    say("watching every %d s: acts when %s and at least %d services stay suspended for %d s; at most one "
        "repair per %d min; paused after %d repairs within %d min",
        POLL_MS / 1000, HOME_APP, MIN_SERVICES, (DEBOUNCE_LOOKS - 1) * POLL_MS / 1000, COOLDOWN_S / 60,
        PAUSE_AFTER, PAUSE_WINDOW_S / 60);
#ifdef DRY_RUN
    (void) fix; /* the dry run never repairs */
    say("dry run: it only logs what it would do");
#endif
    if (access(KILL_SWITCH, F_OK) == 0) say("%s is there: the guard only logs while it stays", KILL_SWITCH);
    notify("ps5-wake-guard " VERSION MODE ": watching");

    long start = clock_s(), last_act = 0, times[PAUSE_AFTER] = {0};
    long before_mono = clock_s(), before_wall = wall_s(), slept_at = 0;
    int acted = 0, repairs = 0, streak = 0, said_wait = 0, said_error = 0, after_sleep = 0, said_stuck = 0;
    for (;;) {
        /* A real sleep: the last wait took far longer than POLL_MS on either clock. */
        long gap = clock_s() - before_mono, wall_gap = wall_s() - before_wall;
        if (wall_gap > gap) gap = wall_gap;
        if (gap >= SLEEP_GAP_S) {
            say("the console really slept (about %ld s between two looks); standing down until everything is "
                "running again: after a real sleep the system resumes the apps itself",
                gap);
            after_sleep = 1;
            slept_at = clock_s();
            said_stuck = 0;
            streak = 0;
            said_wait = 0;
        }

        int home, services;
        int f = fault_now(0, &home, &services);
        if (f < 0) {
            if (!said_error) say("cannot list processes (errno %d); still watching", errno);
            said_error = 1;
            f = 0;
        }
        if (after_sleep) {
            if (!f) {
                say("after the real sleep the system has resumed the apps; watching again");
                after_sleep = 0;
            } else if (!said_stuck && clock_s() - slept_at >= STUCK_NOTE_S) {
                say("%s and %d services are still suspended %d min after a real sleep; the guard does not repair "
                    "a wake from a real sleep. If the screen is black, run ps5-wake-fix.elf by hand",
                    HOME_APP, services, STUCK_NOTE_S / 60);
                notify("ps5-wake-guard: still suspended after a real sleep; not repairing");
                said_stuck = 1;
            }
            before_mono = clock_s();
            before_wall = wall_s();
            usleep(POLL_MS * 1000);
            continue;
        }
        if (!f) {
            if (streak >= 3)
                say("the suspended state cleared by itself after about %d s", (streak - 1) * POLL_MS / 1000);
            streak = 0;
            said_wait = 0;
        } else {
            streak++;
        }

        if (streak >= DEBOUNCE_LOOKS) {
            long now = clock_s();
            int seen = (streak - 1) * POLL_MS / 1000;
            if (acted && now - last_act < COOLDOWN_S) {
                if (!said_wait)
                    say("the fault is there again (%s and %d services suspended for %d s); waiting for the "
                        "cooldown, %ld s left",
                        HOME_APP, services, seen, COOLDOWN_S - (now - last_act));
                said_wait = 1;
            } else {
                acted = 1;
                last_act = now;
                said_wait = 0;
                say("fault at guard time %ld s: %s and %d services suspended for %d s", now - start, HOME_APP,
                    services, seen);
                if (access(KILL_SWITCH, F_OK) == 0) {
                    say("kill switch is on (%s): not repairing", KILL_SWITCH);
                    fault_now(1, &home, &services);
                    notify("ps5-wake-guard: black screen fault found; kill switch on, not repairing");
                } else {
#ifdef DRY_RUN
                    say("would repair now (dry run)");
                    fault_now(1, &home, &services);
                    notify("ps5-wake-guard dry run: would repair now");
#else
                    say("repairing now (repair %d)", repairs + 1);
                    notify("ps5-wake-guard: black screen after rest found; repairing");
                    outcome o = fix();
                    const char *hs = o.home == 1 ? "replaced" : o.home == 2 ? "resumed, not replaced" :
                                     o.home == 0 ? "was not suspended" : "NOT brought back";
                    const char *gs = !o.game ? "none resumed" : o.game < 0 ? "closed when the home screen was replaced" :
                                     o.game_alive ? "still running after the watch" : "did NOT survive the watch";
                    say("repair %d done: %d were suspended, %d still are; home screen app: %s; game: %s", repairs + 1,
                        o.found, o.left, hs, gs);
                    notify("ps5-wake-guard " VERSION ": %d of %d brought back. Home screen: %s. Game: %s.",
                           o.found - o.left, o.found, hs, gs);
                    streak = 0;
#endif
                    /* The pause: PAUSE_AFTER repairs (or, in the dry run, would-be repairs) within the window. */
                    times[repairs % PAUSE_AFTER] = now;
                    repairs++;
                    if (repairs >= PAUSE_AFTER && now - times[repairs % PAUSE_AFTER] < PAUSE_WINDOW_S) {
#ifdef DRY_RUN
                        say("(dry run) the real guard would pause now: %d repairs within %d min; still watching",
                            PAUSE_AFTER, PAUSE_WINDOW_S / 60);
#else
                        say("guard paused: %d repairs within %d min; it ends now (load it again to restart it)",
                            PAUSE_AFTER, PAUSE_WINDOW_S / 60);
                        notify("ps5-wake-guard paused after %d repairs in %d min", PAUSE_AFTER, PAUSE_WINDOW_S / 60);
                        return 2;
#endif
                    }
                }
            }
        }
        before_mono = clock_s(); /* measured from here, so a repair's own 70 s never looks like a sleep */
        before_wall = wall_s();
        usleep(POLL_MS * 1000);
    }
}
#endif

static void *lookup(const char *symbol) {
    /* libkernel is module 0x2001 in most processes and 0x1 in a few; nothing is loaded for this lookup. */
    static const uint32_t handles[] = {0x2001, 0x1};
    for (int i = 0; i < 2; i++) {
        intptr_t addr = kernel_dynlib_dlsym(-1, handles[i], symbol);
        if (addr > 0) {
            say("%s found in module 0x%x", symbol, handles[i]);
            return (void *) addr;
        }
    }
    say("%s not found; that step is skipped", symbol);
    return NULL;
}

#ifdef GUARD
int main(void) {
    g_file = open(LOG_FILE, O_WRONLY | O_CREAT | O_APPEND, 0644);
    say("ps5-wake-guard " VERSION MODE " start, console time %ld", (long) time(NULL));
    g_resume_process = (int (*)(pid_t)) lookup("sceKernelResumeProcess");
    (void) g_suspend_process;
    int result = guard();
    say("end, result %d", result);
    if (g_file >= 0) close(g_file);
    return result;
}
#else
int main(void) {
    g_file = open(LOG_FILE, O_WRONLY | O_CREAT | O_APPEND, 0644);
    time_t now = time(NULL);
    say("ps5-wake-fix " VERSION
#if defined(SELFTEST)
        " SELFTEST"
#elif defined(RESUSPEND_CDLG)
        " RESUSPEND_CDLG"
#endif
        " start, console time %ld", (long) now);
#ifndef RESUSPEND_CDLG
    g_resume_process = (int (*)(pid_t)) lookup("sceKernelResumeProcess");
#endif
#if defined(SELFTEST) || defined(RESUSPEND_CDLG)
    g_suspend_process = (int (*)(pid_t)) lookup("sceKernelSuspendProcess");
#endif
#if defined(SELFTEST)
    int result = selftest();
#elif defined(RESUSPEND_CDLG)
    (void) g_resume_process;
    int result = resuspend_dialog();
#else
    (void) g_suspend_process;
    outcome o = fix();
    int result = o.found < 0 || o.left != 0 || o.home < 0;
    if (o.found < 0) {
        notify("ps5-wake-fix: could not list processes");
    } else if (!o.found) {
        say("nothing to resume");
        notify("ps5-wake-fix: nothing is suspended");
    } else {
        const char *home = o.home == 1 ? "replaced" : o.home == 2 ? "resumed, not replaced" :
                           o.home == 0 ? "was not suspended" : "NOT brought back";
        const char *game = !o.game ? "none resumed" : o.game < 0 ? "closed when the home screen was replaced" :
                           o.game_alive ? "still running after the watch" : "did NOT survive the watch";
        say("done: %d were suspended, %d still are; home screen app: %s; game: %s", o.found, o.left, home, game);
        notify("ps5-wake-fix " VERSION ": %d of %d brought back. Home screen: %s. Game: %s.", o.found - o.left,
               o.found, home, game);
    }
#endif
    say("end, result %d", result);
    if (g_file >= 0) close(g_file);
    return result;
}
#endif
