#!/bin/bash
# A process whose starter has ended doesn't get the permissions of the process that has the starter's number now: who answers
# is known by who started whom, not by a number. And an answer asked for with a version that isn't the process's is refused.
# Run on Linux, beside a boot (`juicebox-ci up`). Small Linux processes in the boot's PID namespace use up the numbers in between.
set -uo pipefail
launchd=$(ps -eo pid=,args= | awk '$2 == "/sbin/launchd" { print $1; exit }'); [ -n "$launchd" ] || { echo "no launchd: juicebox-ci up first"; exit 2; }
d=/tmp/responsible-number; in_macos() { juicebox-ci run --timeout 120 -- "$@"; }
in_macos /bin/bash -c "rm -rf $d; mkdir $d && xcrun clang -Wno-deprecated-declarations -O1 -framework ApplicationServices -o $d/answers \"\$1\"" build "$(dirname "$0")/responsible.c" || exit 2
in_macos /bin/bash -c "$d/answers version" | tee /tmp/responsible-number.$$; said=$(cat /tmp/responsible-number.$$); rm -f /tmp/responsible-number.$$
[ "$said" = $'asked with its own version: answered\nasked with another version: No such process' ] || exit 1
read -r first child answers <<< "$(in_macos /bin/bash -c "$d/answers leave $d")"
[ -n "${answers:-}" ] && [ "$first" = "$answers" ] || { echo "started: '${first:-}' '${child:-}' '${answers:-}'"; exit 1; }
# round to just before its number
nsenter -t "$launchd" -p python3 -c '
import os, sys
first, last, round = int(sys.argv[1]), 0, False
while True:
    pid = os.fork()
    if pid == 0: os._exit(0)
    os.waitpid(pid, 0)
    round = round or pid < last
    if round and first - 100 <= pid: break
    last = pid
' "$first" || exit 2
in_macos /bin/bash -c "$d/answers take $first $d" || { echo "nobody got the number $first"; exit 1; }
rights=$(in_macos /bin/bash -c "for i in \$(seq 50); do [ -s $d/rights ] && break; sleep 0.2; done; cat $d/rights; $d/answers rights; rm -rf $d")
echo "$rights"; [ "$rights" = $'0 0 0 0 1\n1 1 1 1 0' ] && echo "ok    the process left behind has no permission, this shell's program has them"
