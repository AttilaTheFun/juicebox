# A crash's report (tools/calls/crash-report.sh as tester), each part right or WRONG; in
# /Volumes/SystemRoot/root/shots/crash-report.txt, ending with "done". On demand, not in regression.sh, while system
# jobs still crash-loop at boot (ReportCrash then throttles, and a report may not come: docs/tracing.md):
#   JUICEBOX_CRASH_REPORTS=20 bash tools/harness/boot-run.sh tools/harness/runs/crash-report.sh 400
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 60
O=/Volumes/SystemRoot/root/shots; /bin/mkdir -p $O
cd /Users/tester
(
echo start
/bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /usr/bin/env DEVELOPER_DIR=$DEVELOPER_DIR /bin/bash crash-report.sh; echo "[exit $?]"
echo done
) > $O/crash-report.txt 2>&1
echo RUN-DONE
