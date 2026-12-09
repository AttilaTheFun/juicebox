# What a debugger needs of the kernel, each check right or WRONG (tools/calls: ptrace.c as root and as tester,
# dyldinfo.c, cancel-msg.c, processes/proc-knotes.c, lldb-check.sh as root, which a debugger needs on a Mac too, and
# crash-report.sh as tester, a crash's report); in
# /Volumes/SystemRoot/root/shots/tracing.txt, ending with "done". The sources are in /Users/tester (setup.sh).
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 15
O=/Volumes/SystemRoot/root/shots; /bin/mkdir -p $O
cd /Users/tester
(
echo start
for t in ptrace dyldinfo cancel-msg proc-knotes; do /usr/bin/xcrun clang -O1 -o $t $t.c 2>&1 | /usr/bin/grep -v warning | /usr/bin/head -3; done
echo "== ptrace as root"; ./ptrace; echo "[exit $?]"
echo "== ptrace as tester"; /usr/bin/sudo -u tester -H ./ptrace; echo "[exit $?]"
echo "== dyldinfo"; ./dyldinfo; echo "[exit $?]"
echo "== cancel-msg"; ./cancel-msg; echo "[exit $?]"
echo "== proc-knotes (process knotes, 3000 children watched as launchd watches its jobs)"; ./proc-knotes stress 3000 20; echo "[exit $?]"
echo "== lldb as root"; /bin/bash lldb-check.sh; echo "[exit $?]"
echo "== crash report as tester"; /bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /usr/bin/env DEVELOPER_DIR=$DEVELOPER_DIR /bin/bash crash-report.sh; echo "[exit $?]"
echo done
) > $O/tracing.txt 2>&1
echo RUN-DONE
