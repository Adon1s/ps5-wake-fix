# ps5-wake-fix

A payload for jailbroken PS5 consoles that brings the console back when it shows **a black screen after rest
mode**, without a restart and without losing the jailbreak. In our real tests, the game that was open kept
running.

New in 0.4: **the guard**, a version that stays loaded and does the repair by itself, about 20 seconds after the
black screen appears. Nothing to do by hand.

## Do you need this?

**Only if your console wakes from rest mode to a black screen** that stays black (see "The problem it fixes").
We know this happens with the **kstuff 1.15 "mrk" build** (`kstuff-1.15-12.60-dr-stable-mod-by-mrk.elf`).

- **If rest mode works on your setup, don't install anything from here.** The payloads can only help with that
  one fault; on a console that wakes normally they add nothing, and the guard adds a small risk (below).
- **Not sure?** Put the console in rest mode once without these payloads and wake it. Give it 2 minutes: some
  kstuff builds keep the screen black for 20 to 30 seconds after a normal wake while they check their patch. If
  the home screen comes back by itself, you don't need this.
- **Newer kstuff builds that really sleep** (in our tests: drakmor's 1.15 test6 and test6a, and kstuff-lite
  v1.11) did not have this fault. Don't run the guard with them.

> **If you installed guard 0.4.0, replace it with 0.4.1, or remove it if rest mode works for you.** 0.4.0 could
> mistake a normal wake on kstuff test6/test6a for the fault (those builds keep the apps paused for 20 seconds or
> more after the wake). It then "repaired" a wake that needed nothing, the home screen app kept crashing, and the
> console restarted itself (the game was lost, and the jailbreak too). 0.4.1 notices that the console really slept
> and leaves that wake alone, but the safest choice on those builds is not to run the guard at all.

**Status: beta.** Tested on one console (see "Tested on"). Reports from other consoles and firmwares are very
welcome (see "Report a result").

## Download

**[⬇ Download ps5-wake-guard.elf](https://github.com/Adon1s/ps5-wake-fix/releases/latest/download/ps5-wake-guard.elf)**
(the guard, for consoles that have the black-screen fault: load it once after the jailbreak, or put it in your
autoload list; it repairs by itself)

**[⬇ Download ps5-wake-fix.elf](https://github.com/Adon1s/ps5-wake-fix/releases/latest/download/ps5-wake-fix.elf)**
(the one-shot repair: run it by hand when the screen is still black 2 minutes after a wake)

Optional:
[ps5-wake-guard-dryrun.elf](https://github.com/Adon1s/ps5-wake-fix/releases/latest/download/ps5-wake-guard-dryrun.elf)
(the guard's watch without the repair, see "Dry run") and
[ps5-wake-fix-selftest.elf](https://github.com/Adon1s/ps5-wake-fix/releases/latest/download/ps5-wake-fix-selftest.elf)
(a quick check on a healthy console, see "Self-test").

The links always give the newest version. Release notes, checksums and older versions are on the
[releases page](https://github.com/Adon1s/ps5-wake-fix/releases).

## The problem it fixes

- The console goes to rest mode, by itself or because you chose it, with or without a game open.
- When it comes back, the TV gets a signal but the screen stays black. The controller does nothing, and the PS
  button does nothing.
- The console still answers on the network: your payload loader and FTP still work.

Until now the only way out was holding the power button, which loses the jailbreak.

## What actually goes wrong

The console's kernel log shows the same pattern every time we caught it:

1. Going to rest, the system suspends its background services, the home screen app and the game, if one is open.
2. A moment later the console is already back up: it never really sleeps. The logged wake cause is `MAIN_SOC`
   (within about 0.1 s) or `BLUETOOTH` (about 1 s).
3. On the way back it logs `forceResumeAllApps()`, but resumes **nothing**. Every one of those processes stays
   suspended: hence the black screen.

On our console this happens with the **kstuff 1.15 "mrk" build** (`kstuff-1.15-12.60-dr-stable-mod-by-mrk.elf`),
even with nothing else loaded. With kstuff-lite v1.11 the console slept for real and woke fine every time we tried. The
1.15 builds add a sleep/resume layer; why it ends this way is not known, and the real fix belongs in that
code. Until then, this payload repairs the result.

The mrk build has one advantage worth keeping: going into rest, the open game pauses properly, so after the repair
the game continues where you left it. (A newer 1.15 test build we tried sleeps and wakes fine, but closes the game
on the way into rest.)

## What the repair does

| Step | What |
| --- | --- |
| 1 | Resumes the suspended system services, with the same kernel call the system itself uses. |
| 2 | Replaces the hung home screen app: it ends it, the system starts a new one by itself, and the payload waits until the new one has signed the user in. |
| 3 | The game, last. In our tests the system resumed it by itself a few seconds after a user was signed in. If it is still suspended, the payload resumes it. Then it watches the game for 60 seconds. |

The repair itself takes about 10 seconds, plus the 60-second watch. It kills nothing except the hung home screen
app, and when nothing is suspended it does nothing at all. The one thing it must not do is run in the middle of a
normal wake, while the system is still resuming (see the 2-minute rule under "How to use the one-shot repair").

**Why the order matters:** an earlier version resumed everything at once. The picture came back, but nobody was
signed in, and the game crashed 28 seconds later. Bringing the home screen and the sign-in back first is what let
the system resume the game properly.

## The guard (0.4): automatic repair

`ps5-wake-guard.elf` stays loaded and checks the console every 2 seconds. It repairs only when **all** of these
are true:

- the home screen app (`SceShellUI`) is suspended;
- at least 8 system services are suspended (the fault has 16);
- both have been true for **20 seconds in a row**. A normal rest or app switch suspends things for well under a
  second, so the guard leaves those alone.

Then it runs the repair above, exactly as the one-shot payload does, with notifications such as
`ps5-wake-guard: black screen after rest found; repairing` and, at the end,
`ps5-wake-guard 0.4: 18 of 18 brought back. Home screen: replaced. Game: still running after the watch.`

Limits, so that it can never loop:

- at most one repair every 5 minutes;
- after 3 repairs within 30 minutes it stops (`ps5-wake-guard paused`); load it again to restart it;
- if the file `/data/ps5-wake-fix.disable` exists, it only logs and repairs nothing (a kill switch you can set
  over FTP);
- only one guard runs at a time: it names itself `ps5-wake-guard` and a second copy ends at once;
- **after a real sleep it stands down** (0.4.1): when two of its looks are 10 seconds or more apart, the console
  really slept, which the black-screen fault never does. The guard then leaves the wake to the system and watches
  again once everything is running. If things are still paused 5 minutes after a real sleep, it says so in the log
  and a notification, and still repairs nothing: run `ps5-wake-fix.elf` by hand in that case.

It uses about 4 MB of memory and one process list every 2 seconds.

**How to use it** (only if your console has the fault, see "Do you need this?"): load `ps5-wake-guard.elf` once
after each jailbreak, after kstuff. With Payload Manager's
autoload, put it in the list after kstuff and its pause, for example
`kstuff, !15000, ps5-wake-guard, ...`. That's all: after a rest the home screen comes back by itself, about 30
seconds later, with your game where you left it.

**With the mrk build the console never really sleeps**, so rest mode saves no power and every rest costs one
repair. If the console goes to rest by itself a lot (the power-saving timer), consider **Don't Put in Rest Mode**
(see "Avoid the problem").

### Dry run

`ps5-wake-guard-dryrun.elf` is the same watch without the repair: when the fault is there it logs
`would repair now (dry run)` and the list of suspended processes, and changes nothing. Use it first if you want
to see whether the guard would ever act on your console when it should not. It uses the same process name, so
only one of the two can run.

## How to use the one-shot repair

**Store it before you need it.** Put `ps5-wake-fix.elf` in your payload loader now, while the console works.

**When the screen is still black 2 minutes after the console woke from rest mode**, use a phone or PC on the
same network. Don't run it sooner: some kstuff builds keep everything paused for 20 to 30 seconds after a normal
wake, and the repair would then interfere with the system's own resume.

- **Payload Manager:** open its web page (`http://<console address>:8084`) and run `ps5-wake-fix.elf`.
- **Any other ELF loader:** send `ps5-wake-fix.elf` to it the way you normally do (for example, port 9021).

Then wait about 75 seconds. The home screen should come back with your user signed in, and your game should still
be in the background. You will see a notification such as:

```
ps5-wake-fix 0.3: 18 of 18 brought back. Home screen: replaced. Game: still running after the watch.
```

If your console does not sign you in automatically, the payload shows `ps5-wake-fix: sign in to continue` and
waits up to 90 seconds. This case has not been tested (the same holds for the guard).

## What it reports

- A notification on the screen when it is done.
- A log file on the console, readable over FTP: `/data/ps5-wake-fix.log` (lines starting `[wake-fix]`) for the
  one-shot payload, `/data/ps5-wake-guard.log` (lines starting `[wake-guard]`) for the guard. The guard writes
  only when it starts and when something happens.
- The same lines in the kernel log, if you run a kernel log server (klogsrv, port 3232).

## Tested on

| | |
| --- | --- |
| Console | PS5 Slim |
| Firmware | 12.40 |
| kstuff | 1.15 (mrk build) |
| Loader | Payload Manager 0.6.3 |
| Game | GTA VI |
| One-shot (0.3) | Four real faults (one with GTA open, three without a game): console back each time; the open game kept running |
| Guard (0.4) | Two real faults with GTA in a mission, one loaded by hand and one from autoload: repaired by itself 20 seconds after the wake, signed in, game back in its mission about 30 seconds after the wake |
| Dry run (0.4) | One real fault: `would repair now` after 20 seconds; then 21 minutes of normal play (pause menu, home screen and back, closing and starting the game): no false trigger |
| Guard 0.4.0 on test6a | **Wrong repair**: a real sleep, then kstuff held the apps paused for its patch check; the guard took that for the fault, and the console restarted itself. Fixed in 0.4.1 (PC tests; console test pending) |

Not tested: other firmwares, other kstuff builds, other games, consoles without automatic sign-in, rest mode
started by the power-saving timer, and the guard's 5-minute and 30-minute limits on a real console (they are
covered by the PC tests). The payload finds the system calls it needs at run time instead of using fixed
addresses, which should help on other firmwares, but that is not proven.

## Avoid the problem

Set **Settings > System > Power Saving > Set Time Until PS5 Enters Rest Mode** to **Don't Put in Rest Mode**, and
don't choose rest mode yourself. Closing the game first does **not** help: the fault also happens with no game
open.

## Report a result

Please open an issue with:

- console model, firmware, kstuff build and payload loader;
- the game that was open, if any;
- what you saw, and the `[wake-fix]` or `[wake-guard]` lines from the log file.

Results where it did **not** work are the most useful, and so is any line where the guard acted when nothing was
wrong.

## Self-test (optional)

`ps5-wake-fix-selftest.elf` is a rehearsal for a healthy console. It suspends one harmless background service
(`SceDiscordDaemon`) for a moment, twice, and brings it back with the payload's own code. It also checks that a
user is signed in and that the home screen app was not touched. It ends with `selftest: ... PASSED` or `FAILED` in
the log and as a notification. Run it once if you want to know whether the payload works on your firmware before
you need it.

## Build

With [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) installed and `PS5_PAYLOAD_SDK` set:

```
prospero-clang -Wall -Werror -O2 -o ps5-wake-fix.elf wake_fix.c -lSceSystemService -lSceUserService
prospero-clang -Wall -Werror -O2 -DSELFTEST -o ps5-wake-fix-selftest.elf wake_fix.c -lSceSystemService -lSceUserService
prospero-clang -Wall -Werror -O2 -DGUARD -o ps5-wake-guard.elf wake_fix.c -lSceSystemService -lSceUserService
prospero-clang -Wall -Werror -O2 -DGUARD -DDRY_RUN -o ps5-wake-guard-dryrun.elf wake_fix.c -lSceSystemService -lSceUserService
```

The one-shot and self-test builds are unchanged from 0.3: the 0.4 source builds them byte for byte.

`sh test/run.sh` builds the payload against a pretend console on a PC (any C compiler) and runs 30 scenarios. For
the one-shot payload: a game that survives, one that crashes, one that closes with the home screen app, nobody
signing in, a refused kill, and more. For the guard, on a pretend clock: a normal rest and a slow wake (no
repair), too few services suspended (no repair), the real fault (one repair), the fault coming back (the 5-minute
limit), 4 faults in 20 minutes (paused after 3), the kill switch, a second copy, the dry run, and real sleeps with a
long hold after the wake (no repair), a hold that never ends (no repair, a note after 5 minutes), and a real
fault after a real sleep (one repair). It tests the
payload's own steps, not the real console.

## License

Copyright (C) 2026 Steven Yates. GPL-3.0-or-later: see `LICENSE`.
