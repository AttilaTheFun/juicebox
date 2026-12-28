#!/bin/bash
# An orphan is taken away when it ends, also when launchd had once started a process with its ID (see orphan-numbers.c);
# and launchd's own jobs aren't: it reads how each ended. Run on Linux, beside a boot (`juicebox-ci up`). Small Linux
# processes in the boot's PID namespace use up the IDs in between (some seconds). Exits 1 if an orphan stays or a job's end is lost.
set -uo pipefail
launchd=$(ps -eo pid=,args= | awk '$2 == "/sbin/launchd" { print $1; exit }')
[ -n "$launchd" ] || { echo "no launchd: juicebox-ci up first"; exit 2; }
juicebox-ci run --timeout 120 -- /bin/bash -c 'xcrun clang -O1 -o /tmp/orphan-numbers "$1"' build "$(dirname "$0")/orphan-numbers.c" || exit 2

# 20 jobs that end with status 7: their IDs, and what launchd read of their end
jobs=$(juicebox-ci run --root --timeout 120 -- /bin/bash -c '
	mkdir -p /tmp/orphan-jobs; chmod 777 /tmp/orphan-jobs
	for i in $(seq 1 20); do launchctl submit -l orphan-numbers.$i -- /bin/sh -c "echo \$\$ >> /tmp/orphan-jobs/$i; exit 7"; done
	sleep 4
	for i in $(seq 1 20); do
		echo "$(head -1 /tmp/orphan-jobs/$i) $(launchctl list orphan-numbers.$i | sed -n "s/.*LastExitStatus\" = \([0-9]*\);.*/\1/p")"
		launchctl remove orphan-numbers.$i
	done
	rm -r /tmp/orphan-jobs')
ids=$(awk '$1 ~ /^[0-9]+$/ { print $1 }' <<< "$jobs" | sort -n)
read_right=$(awk '$2 == 1792' <<< "$jobs" | wc -l) # (7 << 8)
echo "20 jobs: $(wc -w <<< "$ids") IDs, $read_right with the status they ended with"
[ "$(wc -w <<< "$ids")" = 20 ] && [ "$read_right" = 20 ] || { echo "$jobs"; exit 1; }

# round to just before the first of them
first=$(head -1 <<< "$ids")
nsenter -t "$launchd" -p python3 -c '
import os, sys
first, last, round = int(sys.argv[1]), 0, False
while True:
    pid = os.fork()
    if pid == 0: os._exit(0)
    os.waitpid(pid, 0)
    round = round or pid < last
    if round and first - 400 <= pid: break
    last = pid
' "$first" || exit 2
juicebox-ci run --timeout 200 -- /tmp/orphan-numbers $ids
