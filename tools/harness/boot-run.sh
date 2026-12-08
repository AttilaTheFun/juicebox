#!/bin/bash
# Boots the container once with a run script and waits for it: boot-run.sh <run script> <seconds> [marker]
#   The run script is put where the root's LaunchDaemon runs it once, as root, about 15 s into the boot
#   (<root>/private/var/db/agent-sim-run.sh); its output is /tmp/agent-sim-run.out. The boot ends when the run script
#   prints the marker (default RUN-DONE) or the seconds are up. TASKSET=<list> holds the boot to those processors.
#   Paths: ROOT (default /root/macos2/root), JUICEBOX (default /root/juicebox).
RUN=${1:?usage: boot-run.sh <run script> <seconds> [marker]}; SECONDS_UP=${2:-300}; MARK=${3:-RUN-DONE}
ROOT=${ROOT:-/root/macos2/root}; JUICEBOX=${JUICEBOX:-/root/juicebox}
# (a boot left from before: its boot.sh, its server, its processes)
for p in $(ps -eo pid,args | awk '/juicebox\/boo[t]\.sh/ {print $1}'); do kill -9 $p 2>/dev/null; done
pkill -9 -x darlingserver 2>/dev/null; sleep 2
for i in 1 2 3 4 5 6 7 8 9 10; do pgrep -x mldr > /dev/null || break; pkill -9 -x mldr; sleep 1; done
rm -f /tmp/agent-sim-run.out /tmp/applehost-trace.log
cp "$RUN" "$ROOT/private/var/db/agent-sim-run.sh"
${TASKSET:+taskset -c $TASKSET} bash "$JUICEBOX/boot.sh" "$ROOT" /sbin/launchd "$SECONDS_UP" > /tmp/boot.out 2>&1 &
BOOT=$!
for i in $(seq 1 "$SECONDS_UP"); do grep -q "$MARK" /tmp/agent-sim-run.out 2>/dev/null && break; kill -0 $BOOT 2>/dev/null || break; sleep 1; done
for p in $(ps -eo pid,args | awk '/juicebox\/boo[t]\.sh/ {print $1}'); do kill -9 $p 2>/dev/null; done
pkill -9 -x darlingserver 2>/dev/null; sleep 2
grep -q "$MARK" /tmp/agent-sim-run.out 2>/dev/null
