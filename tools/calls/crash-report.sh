# A crash's report (ReportCrash's .ips in ~/Library/Logs/DiagnosticReports), each part right or WRONG, and the exit
# status the number of WRONG ones: crasher.c's bad pointer, as the user whose reports these are.
#   bash crash-report.sh      (as tester, with crash reports on: runs/crash-report.sh; docs/tracing.md "Crash reports")
# On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1; 2026-12-09): the report within 2 s, and
#   exception: EXC_BAD_ACCESS KERN_INVALID_ADDRESS at 0x0000000000000010 | termination: Segmentation fault: 11
#   faulting thread: queue com.apple.main-thread | frame 0: crash_here crasher.c:13
cd "$(dirname "$0")"
xcrun clang -g -O0 -o crasher crasher.c || exit 1
D=$HOME/Library/Logs/DiagnosticReports
wrong=0
say() { if [ "$1" = 0 ]; then echo "$2: right"; else echo "$2: WRONG"; wrong=$((wrong + 1)); fi; }
get() { plutil -extract "$1" raw -o - /tmp/crash-report.$$.json 2>/dev/null; }

ls "$D" > /tmp/crash-report.$$.before 2>/dev/null
start=$(date +%s)
./crasher segv > /dev/null 2>&1; status=$?
echo "crasher: exit status $status after $(( $(date +%s) - start )) s"
say $([ $status = 139 ]; echo $?) "the crash ends the program with SIGSEGV"
report=""
for i in $(seq 1 30); do
	report=$(ls -t "$D" 2>/dev/null | grep '^crasher-.*\.ips$' | grep -vxFf /tmp/crash-report.$$.before | head -1)
	[ -n "$report" ] && break
	sleep 1
done
say $([ -n "$report" ]; echo $?) "a report in DiagnosticReports"
if [ -n "$report" ]; then
	echo "report: $report (after $i s)"
	tail -n +2 "$D/$report" > /tmp/crash-report.$$.json
	t=$(get faultingThread)
	echo "exception: $(get exception.type) $(get exception.subtype) | termination: $(get termination.indicator)"
	echo "faulting thread: $t queue $(get threads.$t.queue) | frame 0: $(get threads.$t.frames.0.symbol) $(get threads.$t.frames.0.sourceFile):$(get threads.$t.frames.0.sourceLine)"
	say $([ "$(get exception.type)" = EXC_BAD_ACCESS ] && get exception.subtype | grep -q "at 0x0000000000000010"; echo $?) "the exception: EXC_BAD_ACCESS at 0x10"
	say $([ "$(get termination.indicator)" = "Segmentation fault: 11" ]; echo $?) "the termination: Segmentation fault: 11"
	say $([ "$(get threads.$t.queue)" = com.apple.main-thread ]; echo $?) "the crashed thread's queue: com.apple.main-thread"
	say $([ "$(get threads.$t.frames.0.symbol)" = crash_here ] && [ "$(get threads.$t.frames.0.sourceLine)" = 13 ]; echo $?) "the first frame: crash_here at crasher.c:13"
fi
rm -f /tmp/crash-report.$$.*
exit $wrong
