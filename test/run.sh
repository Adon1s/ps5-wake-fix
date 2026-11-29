#!/bin/sh
# Run wake_fix.c against the pretend console (test/mock.c) on a PC. Needs only a C compiler.
#   sh test/run.sh      builds the four programs and runs every scenario; prints PASS or FAIL for each
set -e
cd "$(dirname "$0")/.."
out=${TMPDIR:-/tmp}/wake-fix-test
mkdir -p "$out"
CC=${CC:-cc}
$CC -Wall -Werror -O1 -I test/shim -o "$out/fix" wake_fix.c test/mock.c
$CC -Wall -Werror -O1 -I test/shim -DSELFTEST -o "$out/selftest" wake_fix.c test/mock.c
$CC -Wall -Werror -O1 -I test/shim -DGUARD -o "$out/guard" wake_fix.c test/mock.c
$CC -Wall -Werror -O1 -I test/shim -DGUARD -DDRY_RUN -o "$out/dryrun" wake_fix.c test/mock.c
fails=0
# check NAME "ENVIRONMENT" PROGRAM EXIT-CODE "TEXT THAT MUST BE IN THE OUTPUT"
check() {
    name=$1
    set +e
    log=$(env $2 "$out/$3" 2>&1)
    code=$?
    set -e
    printf '%s\n' "$log" > "$out/$name.log"
    if [ "$code" = "$4" ] && printf '%s' "$log" | grep -q -- "$5"; then
        echo "PASS  $name"
    else
        echo "FAIL  $name (exit $code, wanted $4 and the text: $5)"
        fails=$((fails + 1))
    fi
}
# expect NAME "ENVIRONMENT" PROGRAM EXIT-CODE "TEXT=COUNT" ...: each TEXT must be in exactly COUNT lines
expect() {
    name=$1
    envs=$2
    prog=$3
    want=$4
    shift 4
    set +e
    log=$(env $envs "$out/$prog" 2>&1)
    code=$?
    set -e
    printf '%s\n' "$log" > "$out/$name.log"
    bad=""
    [ "$code" = "$want" ] || bad="exit $code, wanted $want"
    for c in "$@"; do
        text=${c%=*}
        n=${c##*=}
        got=$(printf '%s\n' "$log" | grep -c -- "$text" || true)
        [ "$got" = "$n" ] || bad="$bad; '$text' in $got lines, wanted $n"
    done
    if [ -z "$bad" ]; then
        echo "PASS  $name"
    else
        echo "FAIL  $name ($bad)"
        fails=$((fails + 1))
    fi
}
# The one-shot fix (0.3) and its self-test.
check fault-game-lives   "SCENARIO=fault"                   fix      0 "game: still running after the watch"
check fault-game-crashes "SCENARIO=fault GAME_DIES=28000"   fix      0 "gone after 28 s"
check game-dies-with-ui  "SCENARIO=fault GAME_DIES_ON_UI=1" fix      0 "did not survive step 2"
check user-check-broken  "SCENARIO=fault USER_CHECK=bad"    fix      0 "waited 12 s"
check nobody-signs-in    "SCENARIO=fault NO_LOGIN=1"        fix      0 "still nobody signed in after 90 s"
check kill-refused       "SCENARIO=fault KILL_FAILS=1"      fix      0 "home screen app: resumed, not replaced"
check no-new-home-app    "SCENARIO=fault NO_RESPAWN=1"      fix      1 "no new SceShellUI within 30 s"
check nothing-suspended  "SCENARIO=clean"                   fix      0 "nothing to resume"
check selftest-healthy   "SCENARIO=healthy"                 selftest 0 "PASSED"
# The guard (0.4): a pretend console with a time line (FAULT_AT, BLIP_AT, RUN_FOR in seconds).
G="SCENARIO=clean"
up0="test time is up: 0 suspended=1"
up18="test time is up: 18 suspended=1"
expect guard-normal-rest     "$G BLIP_AT=30 RUN_FOR=120"               guard 0 "repairing now=0" "fault at=0" "$up0"
expect guard-slow-wake       "$G BLIP_AT=30 BLIP_MS=15000 RUN_FOR=120" guard 0 "repairing now=0" "cleared by itself after about 14 s=1" "$up0"
expect guard-dialog-only     "$G RUN_FOR=300"                          guard 0 "repairing now=0" "fault at=0" "$up0"
expect guard-few-services    "$G FAULT_AT=30 FAULT_SERVICES=5 RUN_FOR=120" guard 0 "repairing now=0" "test time is up: 7 suspended=1"
expect guard-fault           "$G FAULT_AT=30 RUN_FOR=300"              guard 0 "is now called ps5-wake-guard=1" "fault at guard time 50 s: SceShellUI and 16 services suspended for 20 s=1" "repairing now (repair 1)=1" "game: still running after the watch=1" "$up0"
expect guard-cooldown-holds  "$G FAULT_AT=30,140 RUN_FOR=340"          guard 0 "repairing now=1" "waiting for the cooldown, 190 s left=1" "$up18"
expect guard-cooldown-ends   "$G FAULT_AT=30,140 RUN_FOR=600"          guard 0 "repairing now=2" "fault at guard time 350 s=1" "$up0"
expect guard-pause           "$G FAULT_AT=10,400,800,1200 RUN_FOR=1700" guard 2 "repairing now=3" "guard paused:=1" "test time is up=0"
expect guard-3-in-33-min     "$G FAULT_AT=10,1000,2000 RUN_FOR=2200"   guard 0 "repairing now=3" "guard paused:=0" "$up0"
expect guard-kill-switch     "$G KILL_SWITCH=1 FAULT_AT=30 RUN_FOR=200" guard 0 "repairing now=0" "kill switch is on=1" "suspended: SceShellUI=1" "$up18"
expect guard-second-instance "$G SECOND=1 RUN_FOR=60"                  guard 1 "already running (pid 150)=1" "is now called=0" "watching every=0"
expect dryrun-fault          "$G FAULT_AT=30 RUN_FOR=200"              dryrun 0 "guard] would repair now=1" "repairing now=0" "suspended: eboot.bin=1" "$up18"
expect dryrun-normal-rest    "$G BLIP_AT=30 RUN_FOR=120"               dryrun 0 "guard] would repair now=0" "$up0"
expect dryrun-fault-stays    "$G FAULT_AT=10 RUN_FOR=700"              dryrun 0 "guard] would repair now=3" "would pause now=1" "$up18"
# 0.4.1: a build that really sleeps (test6/6a), whose wake keeps the apps suspended for a while. No repair.
expect guard-real-sleep      "$G SLEEP_AT=30 SLEEP_FOR=60 HOLD_AFTER=30 RUN_FOR=300" guard 0 "repairing now=0" "really slept (about 62 s between two looks=1" "watching again=1" "$up0"
expect guard-real-sleep-mono "$G SLEEP_AT=30 SLEEP_FOR=60 HOLD_AFTER=30 RUN_FOR=300 MONO_SKIPS_SLEEP=1" guard 0 "repairing now=0" "really slept=1" "$up0"
expect guard-real-sleep-long-hold "$G SLEEP_AT=30 SLEEP_FOR=600 HOLD_AFTER=90 RUN_FOR=900" guard 0 "repairing now=0" "really slept=1" "watching again=1" "$up0"
expect guard-real-sleep-stuck "$G SLEEP_AT=30 SLEEP_FOR=60 HOLD_AFTER=100000 RUN_FOR=500" guard 0 "repairing now=0" "still suspended 5 min after a real sleep=1" "$up18"
expect guard-sleep-then-fault "$G SLEEP_AT=30 SLEEP_FOR=60 HOLD_AFTER=30 FAULT_AT=300 RUN_FOR=600" guard 0 "repairing now=1" "really slept=1" "$up0"
expect guard-repair-not-sleep "$G FAULT_AT=30 RUN_FOR=300"              guard 0 "repairing now=1" "really slept=0" "$up0"
expect dryrun-real-sleep     "$G SLEEP_AT=30 SLEEP_FOR=60 HOLD_AFTER=30 RUN_FOR=300" dryrun 0 "guard] would repair now=0" "really slept=1" "$up0"
echo "logs: $out"
[ "$fails" = 0 ]
