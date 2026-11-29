#!/bin/sh
# Run wake_fix.c against the pretend console (test/mock.c) on a PC. Needs only a C compiler.
#   sh test/run.sh      builds both programs and runs every scenario; prints PASS or FAIL for each
set -e
cd "$(dirname "$0")/.."
out=${TMPDIR:-/tmp}/wake-fix-test
mkdir -p "$out"
CC=${CC:-cc}
$CC -Wall -Werror -O1 -I test/shim -o "$out/fix" wake_fix.c test/mock.c
$CC -Wall -Werror -O1 -I test/shim -DSELFTEST -o "$out/selftest" wake_fix.c test/mock.c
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
check fault-game-lives   "SCENARIO=fault"                   fix      0 "game: still running after the watch"
check fault-game-crashes "SCENARIO=fault GAME_DIES=28000"   fix      0 "gone after 28 s"
check game-dies-with-ui  "SCENARIO=fault GAME_DIES_ON_UI=1" fix      0 "did not survive step 2"
check user-check-broken  "SCENARIO=fault USER_CHECK=bad"    fix      0 "waited 12 s"
check nobody-signs-in    "SCENARIO=fault NO_LOGIN=1"        fix      0 "still nobody signed in after 90 s"
check kill-refused       "SCENARIO=fault KILL_FAILS=1"      fix      0 "home screen app: resumed, not replaced"
check no-new-home-app    "SCENARIO=fault NO_RESPAWN=1"      fix      1 "no new SceShellUI within 30 s"
check nothing-suspended  "SCENARIO=clean"                   fix      0 "nothing to resume"
check selftest-healthy   "SCENARIO=healthy"                 selftest 0 "PASSED"
echo "logs: $out"
[ "$fails" = 0 ]
