# tools/uitest's XCUITest with a watchdog: a run that fails or hangs (240 s) leaves what was going on at that moment in
# /Volumes/SystemRoot/root/shots/ui-catch/<time>/: the simulator's log of the last minutes, CoreSimulator's, the
# processes, and stack samples of the ones the test waits on, taken while they wait.
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 15
U="/bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /usr/bin/env DEVELOPER_DIR=$DEVELOPER_DIR"
S=$DEVELOPER_DIR/usr/bin/simctl
O=/Volumes/SystemRoot/root/shots; /bin/mkdir -p $O/ui-catch
$U $S boot "iPhone 17"; $U $S bootstatus "iPhone 17" > /dev/null 2>&1
cd /Users/tester/uitest && /bin/rm -rf out.xcresult
start=$(/bin/date "+%Y-%m-%d %H:%M:%S")
$U /bin/bash -c "cd /Users/tester/uitest && $DEVELOPER_DIR/usr/bin/xcodebuild test -project Counter.xcodeproj -scheme CounterUITests -destination 'platform=iOS Simulator,name=iPhone 17' -derivedDataPath dd -resultBundlePath out.xcresult" > $O/xcodebuild.txt 2>&1 &
X=$!
for i in $(/usr/bin/seq 1 240); do /bin/kill -0 $X 2>/dev/null || break; sleep 1; done
if /bin/kill -0 $X 2>/dev/null; then state=hung; else wait $X; r=$?; [ $r -eq 0 ] && state=passed || state="failed $r"; fi
echo "uitest: $state after $i s $(/bin/date +%T)"
if [ "$state" != passed ]; then
	D=$O/ui-catch/$(/bin/date +%H%M%S); /bin/mkdir -p $D; echo "$state" > $D/state.txt
	/bin/cp $O/xcodebuild.txt $D/
	/bin/ps -axo pid,ppid,stat,etime,%cpu,command | /usr/bin/cut -c1-220 > $D/ps.txt
	for name in xcodebuild testmanagerd CounterUITests-Runner Counter XCTRunner SpringBoard backboardd runningboardd; do
		for p in $(/usr/bin/pgrep -x "$name" | /usr/bin/head -2); do /usr/bin/sample $p 3 -file $D/sample-$name-$p.txt > /dev/null 2>&1; done
	done
	$U $S spawn booted /bin/sh -c "log show --style compact --info --start '$start' > /tmp/ui-catch-sim.log 2>&1"
	/bin/cp /private/tmp/ui-catch-sim.log $D/sim.log 2>/dev/null
	/bin/cp /Users/tester/Library/Logs/CoreSimulator/CoreSimulator.log $D/ 2>/dev/null
	/bin/cp "$(/bin/ls -t /Users/tester/Library/Logs/CoreSimulator/*/system.log | /usr/bin/head -1)" $D/sim-system.log 2>/dev/null
	/usr/bin/log show --style compact --info --start "$start" > $D/host.log 2>&1
	/bin/kill $X 2>/dev/null
fi
$U $S shutdown booted > /dev/null 2>&1
echo RUN-DONE
