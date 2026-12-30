#!/bin/bash
# In macOS, in a desktop session: the first start of a downloaded app, from a read-only view (quarantine-first.c is the app and the tool);
# quarantine-first.mac.txt is its output on macOS 27.0.1. Run by quarantine.sh.
here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d /private/tmp/quarantine-first.XXXXXX); cd "$work" || exit 1; trap 'rm -rf "$work" /tmp/quarantine-first.work' EXIT
export FIRST_WORK=$work; echo "$work" > /tmp/quarantine-first.work; xcrun clang -w -o tool "$here/quarantine-first.c" || exit 100
app() { # <name> <flag>
	mkdir -p "$1.app/Contents/MacOS"; cp tool "$1.app/Contents/MacOS/First"; cp /usr/bin/true "$1.app/Contents/MacOS/Other"
	printf '%s' "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleExecutable</key><string>First</string><key>CFBundleIdentifier</key><string>dev.juicebox.first$$.$(tr -d ' ' <<< "$1")</string><key>CFBundlePackageType</key><string>APPL</string><key>LSUIElement</key><true/></dict></plist>" > "$1.app/Contents/Info.plist"
	codesign -f -s - "$1.app" 2> /dev/null; xattr -r -w com.apple.quarantine "$2;65000000;Safari;" "$1.app"; }
start() { perl -e 'alarm 15; exec @ARGV' open -n "$1.app" --args "$work/$2" 2>&1 | sed 's/^/  open said: /'; for _ in $(seq 80); do [ -e "$2" ] && break; sleep 0.1; done; cat "$2" 2> /dev/null || echo "  it didn't run"; }
gone() { for _ in $(seq 120); do [ -z "$(./tool path "$1")" ] && { echo "  the view is gone"; break; }; sleep 0.1; done; ./tool mounts; }
app "First App" 00c3; app Second 00c3; app Moved 01c3
echo "== its first start"; start "First App" one; echo "== mounted then"; ./tool mounts; view=$(./tool path "/First App.app")
echo "== another app beside it"; start Second two > two.txt; grep "the program" two.txt; ./tool mounts | sort
echo "== the user unmounts it, as it runs"; ./tool unmount "$view"; echo "== ... by force"; ./tool unmount "$view" force; ./tool mounts | sort
echo "== the user unmounts the system's"; ./tool unmount /; ./tool unmount / force; ./tool unmount /private/tmp; ./tool unmount "$work"
echo "== a program without the entitlement mounts one"; T=$(getconf DARWIN_USER_TEMP_DIR)AppTranslocation/$(uuidgen); mkdir -p -m 0500 "$T"; ./tool mount "$T" "$work/Second.app"; rmdir "$T"
echo "== the user unmounts one whose app has ended"; touch one.end; sleep 1; ./tool unmount "$view"; ./tool unmount "$view" force
echo "== they end"; gone "/First App.app"; touch two.end; gone /Second.app; [ -e "$view" ] && echo "  its folder is still there" || echo "  its folder is gone"
echo "== an app that a person has moved"; touch three.end; start Moved three
exit 0
