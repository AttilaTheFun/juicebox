# tools/uitest's XCUITest (copied to /Users/tester/uitest by setup.sh): xcodebuild test, its result in
# /Volumes/SystemRoot/root/shots/xcodebuild.txt.
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 15
U="/bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /usr/bin/env DEVELOPER_DIR=$DEVELOPER_DIR"
O=/Volumes/SystemRoot/root/shots; /bin/mkdir -p $O
$U $DEVELOPER_DIR/usr/bin/simctl boot "iPhone 17"; $U $DEVELOPER_DIR/usr/bin/simctl bootstatus "iPhone 17" > /dev/null 2>&1
cd /Users/tester/uitest && /bin/rm -rf out.xcresult
$U /bin/bash -c "cd /Users/tester/uitest && $DEVELOPER_DIR/usr/bin/xcodebuild test -project Counter.xcodeproj -scheme CounterUITests -destination 'platform=iOS Simulator,name=iPhone 17' -derivedDataPath dd -resultBundlePath out.xcresult" > $O/xcodebuild.txt 2>&1
echo "xcodebuild $? $(/bin/date +%T)"
$U $DEVELOPER_DIR/usr/bin/simctl shutdown booted > /dev/null 2>&1
echo RUN-DONE
