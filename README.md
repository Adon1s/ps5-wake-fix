# ps5-wake-fix

A payload for jailbroken PS5 consoles that brings the console back when it shows **a black screen after rest
mode with a game open**, without a restart and without losing the jailbreak. In the one real test of this
version, the game that was open kept running.

**Status: beta.** It worked on one console, with one game, on the first try. Reports from other consoles and
firmwares are very welcome (see "Report a result").

## Download

**[⬇ Download ps5-wake-fix.elf](https://github.com/Adon1s/ps5-wake-fix/releases/latest/download/ps5-wake-fix.elf)**
(the payload; this is the one you need)

[Download ps5-wake-fix-selftest.elf](https://github.com/Adon1s/ps5-wake-fix/releases/latest/download/ps5-wake-fix-selftest.elf)
(optional: a quick check on a healthy console, see "Self-test")

The links always give the newest version. Release notes, checksums and older versions are on the
[releases page](https://github.com/Adon1s/ps5-wake-fix/releases). Then see "How to use it" below.

## The problem it fixes

- You leave a game open and the console goes to rest mode, by itself or because you chose it.
- When it comes back, the TV gets a signal but the screen stays black. The controller does nothing, and the PS
  button does nothing.
- The console still answers on the network: your payload loader and FTP still work.

Until now the only way out was holding the power button, which loses the jailbreak.

## What actually goes wrong

The console's kernel log shows the same pattern every time we caught it (three times):

1. Going to sleep, the system suspends its background services, the home screen app and the game.
2. About one second later the console is already back up. The logged wake cause is `BLUETOOTH`.
3. On the way back it logs `forceResumeAllApps()`, but resumes **nothing**. Every one of those processes stays
   suspended: hence the black screen.

Why the console comes back so fast, and why nothing is resumed, is not known yet.

## What the payload does

| Step | What |
| --- | --- |
| 1 | Resumes the suspended system services, with the same kernel call the system itself uses. |
| 2 | Replaces the hung home screen app: it ends it, the system starts a new one by itself, and the payload waits until the new one has signed the user in. |
| 3 | The game, last. In our test the system resumed it by itself as soon as a user was signed in. If it is still suspended, the payload resumes it. Then it watches the game for 60 seconds. |

It takes about 75 seconds. It kills nothing except the hung home screen app, and when nothing is suspended it
does nothing at all, so it is safe to run on a healthy console.

**Why the order matters:** an earlier version resumed everything at once. The picture came back, but nobody was
signed in, and the game crashed 28 seconds later. Bringing the home screen and the sign-in back first is what let
the system resume the game properly.

## How to use it

**Store it before you need it.** Put `ps5-wake-fix.elf` in your payload loader now, while the console works.

**When the screen is black after rest mode**, use a phone or PC on the same network:

- **Payload Manager:** open its web page (`http://<console address>:8084`) and run `ps5-wake-fix.elf`.
- **Any other ELF loader:** send `ps5-wake-fix.elf` to it the way you normally do (for example, port 9021).

Then wait about 75 seconds. The home screen should come back with your user signed in, and your game should still
be in the background. You will see a notification such as:

```
ps5-wake-fix 0.3: 18 of 18 brought back. Home screen: replaced. Game: still running after the watch.
```

If your console does not sign you in automatically, the payload shows `ps5-wake-fix: sign in to continue` and
waits up to 90 seconds. This case has not been tested.

## What it reports

- A notification on the screen when it is done.
- A log file on the console: `/data/ps5-wake-fix.log`, readable over FTP. Each run adds lines starting with
  `[wake-fix]`.
- The same lines in the kernel log, if you run a kernel log server (klogsrv, port 3232).

## Tested on

| | |
| --- | --- |
| Console | PS5 Slim |
| Firmware | 12.40 |
| kstuff | 1.15 (mrk build) |
| Loader | Payload Manager 0.6.3 |
| Game | GTA VI |
| Result | One real fault: console back in 75 seconds, game still running more than 3 minutes later |

Not tested: other firmwares, other kstuff builds, other games, consoles without automatic sign-in, and running it
more than once on the same fault. The payload finds the system calls it needs at run time instead of using fixed
addresses, which should help on other firmwares, but that is not proven.

## Avoid the problem

Close the game before the console goes to rest mode, or set **Settings > System > Power Saving > Set Time Until
PS5 Enters Rest Mode** to **Don't Put in Rest Mode**.

## Report a result

Please open an issue with:

- console model, firmware, kstuff build and payload loader;
- the game that was open;
- what you saw, and the `[wake-fix]` lines from `/data/ps5-wake-fix.log`.

Results where it did **not** work are the most useful.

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
```

`sh test/run.sh` builds the payload against a pretend console on a PC (any C compiler) and runs nine scenarios:
a game that survives, one that crashes, one that closes with the home screen app, nobody signing in, a refused
kill, and more. It tests the payload's own steps, not the real console.

## License

Copyright (C) 2026 Steven Yates. GPL-3.0-or-later: see `LICENSE`.
