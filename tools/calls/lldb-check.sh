# lldb launching a program to a breakpoint, attaching to a running one and detaching from it; each step right or WRONG,
# and the exit status the number of WRONG ones.
#   bash lldb-check.sh      (as root: a session over ssh gets no permission to debug otherwise)
# On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1, as root; checked 2026-12-09, before the detach step was added):
#   * thread #1, queue = 'com.apple.main-thread', stop reason = breakpoint 1.1 ... lldb-target`work(n=3) at lldb-target.c:8:6
#   lldb launch to a breakpoint: right
#   * thread #1, queue = 'com.apple.main-thread', stop reason = signal SIGSTOP ... libsystem_kernel.dylib`__semwait_signal + 8
#   lldb attach, backtrace through work: right
# The container names the thread by its queue as well, since patch-crash.py (thread names) and applehost's main-thread
# handles (2026-12-09).
cd "$(dirname "$0")"
xcrun clang -g -O0 -o lldb-target lldb-target.c || exit 1
L=$(xcrun -f lldb)
wrong=0
say() { if [ "$1" = 0 ]; then echo "$2: right"; else echo "$2: WRONG"; wrong=$((wrong + 1)); fi; }

out=$("$L" --batch -o "breakpoint set -n work" -o run -o "bt 3" -o kill -- ./lldb-target 3 2>&1)
echo "$out" | grep -E "stop reason|frame #0" | head -2
echo "$out" | grep -q "stop reason = breakpoint"; ok=$?
say $ok "lldb launch to a breakpoint"; [ $ok = 0 ] || echo "$out" | tail -8

./lldb-target 100 > /tmp/lldb-target.out & P=$!
sleep 1
out=$("$L" --batch -p $P -o "bt 4" -o detach 2>&1)
echo "$out" | grep -E "stop reason|frame #|Process .* (stopped|detached)" | head -6
echo "$out" | grep -q "lldb-target\`work"; ok=$?
say $ok "lldb attach, backtrace through work"; [ $ok = 0 ] || echo "$out" | tail -8
sleep 1
echo "$out" | grep -q "Process $P detached" && kill -0 $P 2>/dev/null && [ "$(ps -o stat= -p $P | cut -c1)" != T ]; ok=$?
say $ok "lldb detach, the program goes on"; [ $ok = 0 ] || { echo "$out" | tail -4; ps -o stat= -p $P; }
kill $P 2>/dev/null; wait $P 2>/dev/null
exit $wrong
