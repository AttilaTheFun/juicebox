#!/bin/bash
# Boots the container once with a run script and waits for it: boot-run.sh <run script> <seconds> [marker]
#   The run script is put where the root's LaunchDaemon runs it once, as root, about 15 s into the boot
#   (<prefix>/private/var/db/agent-sim-run.sh, over the root's); its output is /tmp/agent-sim-run.out. The boot ends when the run script
#   prints the marker (default RUN-DONE) or the seconds are up. TASKSET=<list> holds the boot to those processors.
#   Paths: ROOT (default /root/macos2/root), JUICEBOX (default /root/juicebox).
RUN=${1:?usage: boot-run.sh <run script> <seconds> [marker]}; SECONDS_UP=${2:-300}; MARK=${3:-RUN-DONE}
ROOT=${ROOT:-/root/macos2/root}; JUICEBOX=${JUICEBOX:-/root/juicebox}
# (a boot left from before: its boot.sh, its server, its processes)
for p in $(ps -eo pid,args | awk '/juicebox\/boo[t]\.sh/ {print $1}'); do kill -9 $p 2>/dev/null; done
pkill -9 -x darlingserver 2>/dev/null; sleep 2
for i in 1 2 3 4 5 6 7 8 9 10; do pgrep -x mldr > /dev/null || break; pkill -9 -x mldr; sleep 1; done
rm -f /tmp/agent-sim-run.out /tmp/applehost-trace.log
# A lease that is about to make a run flaky says so (docs/ui-flake.md): its PIDs have wrapped (Linux hands a PID out
# again at once, and launchd and SpringBoard then die now and then), or its disk is nearly full
made=$(awk '/^processes/ {print $2}' /proc/stat); most=$(cat /proc/sys/kernel/pid_max)
[ "${made:-0}" -gt "${most:-4194304}" ] && echo "boot-run.sh: WARNING: this lease's PIDs have wrapped ($made tasks made since it started, pid_max $most): launchd and SpringBoard may die; reboot the lease for UI work (docs/ui-flake.md)"
used=$(df --output=pcent "$ROOT" 2>/dev/null | tail -1 | tr -dc 0-9)
[ "${used:-0}" -gt 90 ] && echo "boot-run.sh: WARNING: the disk is ${used}% full: free space before trusting this run"
# (where this boot's part of darlingserver's log starts: its "crash loop:" lines are warned of after it)
DLOG=${DPREFIX:-/root/.macos-prefix}/private/var/log/dserver.log; DSTART=$(stat -c %s "$DLOG" 2>/dev/null || echo 0)
export DPREFIX=${DPREFIX:-/root/.macos-prefix}
. "$(dirname "${BASH_SOURCE[0]}")/layers.sh"; prefix_folder private/var/db
cp "$RUN" "$DPREFIX/private/var/db/agent-sim-run.sh"
${TASKSET:+taskset -c $TASKSET} bash "$JUICEBOX/boot.sh" "$ROOT" /sbin/launchd "$SECONDS_UP" > /tmp/boot.out 2>&1 &
BOOT=$!
for i in $(seq 1 "$SECONDS_UP"); do grep -q "$MARK" /tmp/agent-sim-run.out 2>/dev/null && break; kill -0 $BOOT 2>/dev/null || break; sleep 1; done
for p in $(ps -eo pid,args | awk '/juicebox\/boo[t]\.sh/ {print $1}'); do kill -9 $p 2>/dev/null; done
pkill -9 -x darlingserver 2>/dev/null; sleep 2
# a job that crashed again and again in this boot (darlingserver says it, docs/tracing.md "Jobs disabled in juicebox")
tail -c +$((DSTART + 1)) "$DLOG" 2>/dev/null | grep -a -o "crash loop: .*" | sort -u | sed 's/^/boot-run.sh: WARNING: /'
grep -q "$MARK" /tmp/agent-sim-run.out 2>/dev/null
