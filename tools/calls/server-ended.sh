#!/bin/bash
# When darlingserver goes, a job ends at once and is told how the server ended (juicebox-ci). A visor job waited nearly
# two hours before (2026-12-22, on ci:11): the server had gone and nothing said so. Run on Linux, with nothing else
# in the boot: it ends the server, and leaves a new boot behind.
#   tools/calls/server-ended.sh
set -uo pipefail
failed=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1: $2"; else echo "WRONG: $1: $2, not $3"; failed=1; fi; }
said=$(mktemp)
juicebox-ci up || exit 1
juicebox-ci run --timeout 60 -- /bin/sleep 50 > "$said" 2>&1 & waiting=$!
sleep 3
s=$SECONDS
kill -ABRT "$(pgrep -o -x darlingserver)"
wait $waiting; check "the command that was running" $? 125
[ $((SECONDS - s)) -le 10 ] && echo "ok: it ended after $((SECONDS - s)) s" || { echo "WRONG: it ended after $((SECONDS - s)) s"; failed=1; }
cat "$said"
check "how the server ended" "$(grep -o 'SIG[A-Z]*' "$said" | head -n 1)" SIGABRT
timeout 20 juicebox-ci run -- /usr/bin/true > /dev/null 2>&1; check "a command after it" $? 125
juicebox-ci status > /dev/null; check "juicebox-ci status" $? 1
juicebox-ci up; check "a new boot" $? 0
juicebox-ci run --timeout 60 -- /usr/bin/true; check "a command in it" $? 0
rm -f "$said"
exit $failed
