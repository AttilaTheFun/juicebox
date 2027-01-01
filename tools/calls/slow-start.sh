#!/bin/bash
# A start that takes long, as on a busy machine, still has its GPU: here the server stands still for 40 s right after it
# began, longer than mtlvk waits for a connection by itself. `juicebox-ci up` fails when nothing is drawn. On Linux, with
# nothing else in the boot; it leaves a new boot behind.
#   tools/calls/slow-start.sh
set -uo pipefail
juicebox-ci down > /dev/null
held=$(mktemp)
(
	for ((i = 0; i < 600; i++)); do server=$(pgrep -o -x darlingserver) && break; sleep 0.05; done
	kill -STOP "$server" && echo "$server" > "$held" && sleep 40
	kill -CONT "$server"
) &
began=$SECONDS
juicebox-ci up; status=$?
wait
took=$((SECONDS - began))
server=$(cat "$held"); rm -f "$held"
if [ -z "$server" ] || [ $took -lt 40 ]; then echo "WRONG: the start wasn't held up (it took $took s)"; exit 1; fi
if [ $status != 0 ]; then echo "WRONG: a start held up for 40 s: status $status"; cat /tmp/macos-mtlvk.log; exit 1; fi
echo "ok    a start that took $took s draws"
