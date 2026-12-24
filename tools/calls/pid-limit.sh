#!/bin/bash
# Process ids stay under 100000, macOS' limit (PID_MAX is 99999): past it `ps` says "process id too large". Run on
# Linux, beside a boot (`juicebox-ci up`). Small Linux processes in the boot's PID namespace use the ids up to just under
# the limit first (some seconds), so that the macOS ones go round it. Exits 1 if an id is larger, or `ps` can't read one.
set -uo pipefail
launchd=$(ps -eo pid=,args= | awk '$2 == "/sbin/launchd" { print $1; exit }')
[ -n "$launchd" ] || { echo "no launchd: juicebox-ci up first"; exit 2; }
nsenter -t "$launchd" -p python3 -c '
import os
last = 0
while True:
    pid = os.fork()
    if pid == 0: os._exit(0)
    os.waitpid(pid, 0)
    if pid >= 99960 or pid < last: break
    last = pid
' || exit 2
juicebox-ci run --timeout 60 -- /bin/bash -c '
	largest=0; wrapped=no; last=0
	for i in $(seq 1 60); do
		sleep 5 & pid=$!
		[ $pid -gt $largest ] && largest=$pid
		[ $pid -lt $last ] && wrapped=yes
		last=$pid
		[ "$(ps -o pid= -p $pid | tr -d " ")" = "$pid" ] || { echo "ps does not know process $pid"; exit 1; }
	done
	echo "largest id $largest, went round: $wrapped"
	[ $largest -le 99999 ] && [ $wrapped = yes ]'
