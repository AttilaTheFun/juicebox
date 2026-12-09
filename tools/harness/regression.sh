#!/bin/bash
# The full regression, about 27 minutes: the thread and call tests (direct and trapped), the tracing checks, the simulator's three
# screens against the Mac VM's (compare.py; refs in /root/ref), a clean Visor build, and tools/uitest's XCUITest.
# One summary line per check goes to standard output; everything else to /root/shots.
H=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=${ROOT:-/root/macos2/root}; P=${DPREFIX:-/root/.macos-prefix}; T=$P/Users/tester
# The tests run as tester, whose sudo makes the switch to trapped calls between the two passes (set-user-ID programs
# work since #71; tester's sudo asks nothing, setup.sh). Each pass prints the mode it found.
cat > "$T/xloop.sh" <<'X'
cd /Users/tester
for t in churn own-stack small-stack depth interrupt tsd-table thread-ports; do /usr/bin/xcrun clang -O1 -o $t $t.c 2>&1 | /usr/bin/head -3; done
for mode in direct trapped; do
  if [ $mode = trapped ]; then /usr/bin/sudo -n /usr/bin/touch /private/var/db/applehost-no-direct; fi
  if [ -e /private/var/db/applehost-no-direct ]; then echo "== trapped"; else echo "== direct"; fi
  ./churn | /usr/bin/tail -1; ./churn quiet | /usr/bin/tail -1; ./own-stack | /usr/bin/tail -1
  ./small-stack | /usr/bin/tail -1; ./depth | /usr/bin/tail -2; ./interrupt | /usr/bin/tail -1; ./thread-ports 100000 | /usr/bin/tail -1
  ./tsd-table | /usr/bin/tail -1; ./tsd-table 3 1100 | /usr/bin/tail -1
done
/usr/bin/sudo -n /bin/rm -f /private/var/db/applehost-no-direct
X
rm -f "$P/private/var/db/applehost-no-direct"
bash "$H/boot-run.sh" "$H/runs/xloop.sh" 900 || echo "the thread tests did not finish"
grep -v "posix_spawn\|^start$\|^done$" /root/shots/xloop.txt
# what a debugger needs (runs/tracing.sh): PT_TRACE_ME, TASK_DYLD_INFO, pthread_cancel of a Mach receive, lldb
# (with crash reports on, for crash-report.sh: they are off by default)
JUICEBOX_CRASH_REPORTS=20 bash "$H/boot-run.sh" "$H/runs/tracing.sh" 600 || echo "the tracing checks did not finish"
grep -E ": (right|WRONG)" /root/shots/tracing.txt
bash "$H/boot-run.sh" "$H/runs/screens.sh" 1000 || echo "the screens did not finish"
grep "boot \|home after" /tmp/agent-sim-run.out
python3 "$H/compare.py" /root/ref /root/shots
c0=$(awk '/usage_usec/ {print $2}' /sys/fs/cgroup/cpu.stat); s0=$(awk '/system_usec/ {print $2}' /sys/fs/cgroup/cpu.stat)
bash "$H/boot-run.sh" "$H/runs/visor-build.sh" 1700 || echo "the Visor build did not finish"
c1=$(awk '/usage_usec/ {print $2}' /sys/fs/cgroup/cpu.stat); s1=$(awk '/system_usec/ {print $2}' /sys/fs/cgroup/cpu.stat)
tail -1 /root/shots/build.txt; grep "Elapsed" "$T/visor-build.log" | tail -1
echo "container CPU over the build's boot: $(( (c1 - c0) / 1000000 )) s, of it system $(( (s1 - s0) / 1000000 )) s"
bash "$H/boot-run.sh" "$H/runs/uitest.sh" 600 || echo "the UI test did not finish"
grep -a "TEST \|Executed .* tests\?, with" /root/shots/xcodebuild.txt | tail -2
cat /proc/loadavg
