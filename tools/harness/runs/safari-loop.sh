# Safari launched again and again in one boot of the simulator, to catch its launch flake (about 1 in 10 runs of
# screens.sh: Safari is launched and, 75 s later, the home screen is still what's shown). Each launch keeps its own
# evidence in /Volumes/SystemRoot/root/shots/loop/<n>-*: simctl launch's answer, screenshots 5, 15, 30 and 75 s after
# it, whether Safari's process (the one launch named) is still there, and the simulator's own log over the launch
# (`log show` inside it, into its /tmp, which is the root's /private/tmp: `simctl spawn`'s output doesn't come back
# through a pipe here).
#   boot-run.sh runs/safari-loop.sh 3000      (launches: /Volumes/SystemRoot/root/safari-loop-n, default 12)
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 15
U="/bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /usr/bin/env DEVELOPER_DIR=$DEVELOPER_DIR"
S=$DEVELOPER_DIR/usr/bin/simctl
O=/Volumes/SystemRoot/root/shots/loop; /bin/rm -rf $O; /bin/mkdir -p $O
N=$(/bin/cat /Volumes/SystemRoot/root/safari-loop-n 2>/dev/null || echo 12)
$U $S boot "iPhone 17"; echo "boot $? $(/bin/date +%T)"
$U $S bootstatus "iPhone 17" > /dev/null 2>&1
for i in $(/usr/bin/seq 1 20); do sleep 30; $U $S io booted screenshot $O/try.png > /dev/null 2>&1; n=$(/usr/bin/stat -f %z $O/try.png 2>/dev/null); [ "${n:-0}" -gt 300000 ] && break; done; echo "home after $i tries $(/bin/date +%T)"
$U $S status_bar booted override --time 9:41 --dataNetwork wifi --wifiMode active --wifiBars 3 --cellularMode active --cellularBars 4 --operatorName "" --batteryState charged --batteryLevel 100
sleep 60
for k in $(/usr/bin/seq 1 $N); do
	start=$(/bin/date "+%Y-%m-%d %H:%M:%S")
	$U $S launch booted com.apple.mobilesafari > $O/$k-launch.txt 2>&1
	pid=$(/usr/bin/awk -F': ' '/com.apple.mobilesafari/ {print $2}' $O/$k-launch.txt | /usr/bin/tr -d ' \r')
	t=0
	for at in 5 15 30 75; do
		sleep $((at - t)); t=$at
		$U $S io booted screenshot $O/$k-$at.png > /dev/null 2>&1
	done
	if [ -n "$pid" ] && /bin/ps -p "$pid" > /dev/null 2>&1; then alive=yes; else alive=no; fi
	echo "$k launch pid ${pid:-none} alive at 75 s: $alive ($(/bin/date +%T))" | /usr/bin/tee -a $O/summary.txt
	/bin/ps -axo pid,etime,command | /usr/bin/grep -i "[M]obileSafari\|[W]ebContent\|[S]pringBoard" | /usr/bin/cut -c1-160 > $O/$k-ps.txt 2>&1
	$U $S spawn booted /bin/sh -c "log show --style compact --info --start '$start' --predicate 'process == \"MobileSafari\" OR process == \"SpringBoard\" OR process == \"runningboardd\" OR process BEGINSWITH \"com.apple.WebKit\" OR subsystem == \"com.apple.FrontBoard\"' > /tmp/safari-loop-log.txt 2>&1"
	/bin/cp /private/tmp/safari-loop-log.txt $O/$k-log.txt 2>/dev/null
	$U $S terminate booted com.apple.mobilesafari > /dev/null 2>&1
	sleep 10
done
$U $S shutdown booted > /dev/null 2>&1
echo RUN-DONE
