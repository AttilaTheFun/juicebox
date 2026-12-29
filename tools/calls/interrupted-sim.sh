#!/bin/bash
# interrupted-sim.sh [simulator (booted)] [rounds (12)]: interrupted-sim.c's client and service in a simulator that is
# booted already. Exit 0: every connection worked again after its service had died
U=${1:-booted}; D=$(cd $(dirname $0); pwd); O=${TMPDIR:-/tmp}/interrupted-sim; mkdir -p $O; UP=$(printf '/..%.0s' {1..24}); N=test.interrupted
xcrun -sdk iphonesimulator clang -target arm64-apple-ios27.0-simulator -fblocks -w -Wno-everything -Wno-error -fno-builtin -o $O/i $D/interrupted-sim.c || exit 2; codesign -s - -f $O/i 2>/dev/null
cat > $O/p.plist <<P
<?xml version="1.0"?><plist version="1.0"><dict><key>Label</key><string>$N</string><key>ProgramArguments</key><array><string>$UP$O/i</string><string>s</string><string>s</string></array><key>MachServices</key><dict><key>$N</key><true/></dict><key>KeepAlive</key><true/><key>ThrottleInterval</key><integer>1</integer></dict></plist>
P
S="xcrun simctl spawn $U"
$S launchctl bootout user/foreground/$N 2>/dev/null; $S launchctl bootstrap user/foreground $O/p.plist; echo "bootstrap $?"
$S $O/i ${2:-12}; r=$?
[ $r = 0 ] || { echo "its log's end:"; tail -80 /private/tmp/interrupted-sim.log | cut -c1-400; }
$S launchctl bootout user/foreground/$N; exit $r
