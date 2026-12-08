# The simulator's three screens (home, Settings, Safari, home again), with the status bar held still as on the Mac VM
# the references were taken on (refs.sh). Shots in /Volumes/SystemRoot/root/shots (the lease's /root/shots).
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 15
U="/bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /usr/bin/env DEVELOPER_DIR=$DEVELOPER_DIR"
S=$DEVELOPER_DIR/usr/bin/simctl
O=/Volumes/SystemRoot/root/shots; /bin/mkdir -p $O; /bin/rm -f $O/home.png $O/settings.png $O/safari.png $O/home2.png
$U $S boot "iPhone 17"; echo "boot $? $(/bin/date +%T)"
$U $S bootstatus "iPhone 17" > /dev/null 2>&1
for i in $(/usr/bin/seq 1 20); do sleep 30; $U $S io booted screenshot $O/try.png > /dev/null 2>&1; n=$(/usr/bin/stat -f %z $O/try.png 2>/dev/null); [ "${n:-0}" -gt 300000 ] && break; done; echo "home after $i tries $(/bin/date +%T)"
$U $S status_bar booted override --time 9:41 --dataNetwork wifi --wifiMode active --wifiBars 3 --cellularMode active --cellularBars 4 --operatorName "" --batteryState charged --batteryLevel 100
sleep 60
$U $S io booted screenshot $O/home.png > /dev/null 2>&1
$U $S launch booted com.apple.Preferences; sleep 45; $U $S io booted screenshot $O/settings.png > /dev/null 2>&1
start=$(/bin/date "+%Y-%m-%d %H:%M:%S")
$U $S launch booted com.apple.mobilesafari; sleep 75; $U $S io booted screenshot $O/safari.png > /dev/null 2>&1
# the simulator's log over Safari's launch, from inside it (`simctl spawn`'s output doesn't come back through a pipe
# here; its /tmp is the root's /private/tmp)
$U $S spawn booted /bin/sh -c "log show --style compact --info --start '$start' --predicate 'process == \"MobileSafari\" OR process == \"SpringBoard\" OR process == \"runningboardd\" OR process BEGINSWITH \"com.apple.WebKit\" OR subsystem == \"com.apple.FrontBoard\"' > /tmp/screens-safari-log.txt 2>&1"
/bin/cp /private/tmp/screens-safari-log.txt $O/safari-log.txt 2>/dev/null
# (when Safari is not on screen: is it running)
/bin/ps -axo pid,etime,command | /usr/bin/grep -i "[M]obileSafari\|[W]ebContent" | /usr/bin/cut -c1-160 > $O/safari-ps.txt 2>&1
/bin/cp "$(/bin/ls -t /Users/tester/Library/Logs/CoreSimulator/*/system.log | /usr/bin/head -1)" $O/sim-system.log 2>/dev/null
$U $S terminate booted com.apple.mobilesafari > /dev/null 2>&1; $U $S terminate booted com.apple.Preferences > /dev/null 2>&1; sleep 30
$U $S io booted screenshot $O/home2.png > /dev/null 2>&1
$U $S shutdown booted > /dev/null 2>&1
echo RUN-DONE
