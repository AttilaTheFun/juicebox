#!/bin/bash
# What becomes of com.apple.quarantine when a sandboxed app puts a new version in place through an XPC service without a
# sandbox (quarantine-updater.m), and whether the result opens. In macOS, in a desktop session. Everything it makes is in a new folder
# under the home folder, in one container and one app group of its own. quarantine-updater.mac.txt is its output on macOS
# 27.0.1, and quarantine.sh compares.
here=$(cd "$(dirname "$0")" && pwd); id=dev.juicebox.updater; group=group.dev.juicebox.updater
W=$(mktemp -d "$HOME/updater.XXXXXX"); trap 'pkill -f "$W/"; rm -rf "$W"' EXIT; cd "$W" || exit 100
plist() { printf '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict>%s</dict></plist>' "$1"; }
info() { plist "<key>CFBundleExecutable</key><string>$1</string><key>CFBundleIdentifier</key><string>$2</string><key>CFBundlePackageType</key><string>$3</string><key>CFBundleName</key><string>$1</string><key>LSUIElement</key><true/>$4"; }
# the app to be put in place: it leaves a mark when it runs, and stays
printf '%s' '#include <fcntl.h>
#include <unistd.h>
int main(int n, char **a) { if (n > 1) close(open(a[1], O_CREAT | O_WRONLY, 0644)); sleep(20); return 0; }' > new.c; xcrun clang -o new new.c || exit 100
made() { mkdir -p "$1/New.app/Contents/MacOS" "$1/New.app/Contents/Resources"; cp new "$1/New.app/Contents/MacOS/New"; echo "$2" > "$1/New.app/Contents/Resources/version"; info New "$id.new" APPL > "$1/New.app/Contents/Info.plist"; codesign -f -s - "$1/New.app" 2> /dev/null; }
made next 2; (cd next && ditto -c -k --keepParent New.app ../New.zip)
U="$W/updater.app"; X="$U/Contents/XPCServices/$id.helper.xpc"; mkdir -p "$U/Contents/MacOS" "$U/Contents/Resources" "$X/Contents/MacOS"; cp New.zip "$U/Contents/Resources/"
C=(xcrun clang -fobjc-arc -w -O1 -framework Foundation "-DSERVICE=\"$id.helper\"" "-DGROUP=\"$group\"" "$here/quarantine-updater.m")
"${C[@]}" -DAPP -o "$U/Contents/MacOS/updater" && "${C[@]}" -DHELPER -o "$X/Contents/MacOS/helper" || exit 100
info updater "$id" APPL > "$U/Contents/Info.plist"; info helper "$id.helper" 'XPC!' '<key>XPCService</key><dict><key>ServiceType</key><string>Application</string></dict>' > "$X/Contents/Info.plist"
plist "<key>com.apple.security.app-sandbox</key><true/><key>com.apple.security.application-groups</key><array><string>$group</string></array>" > e.plist
codesign -f -s - "$X" 2> /dev/null; codesign -f -s - --entitlements e.plist "$U" 2> /dev/null; codesign --verify --deep --strict "$U" || exit 100
for way in noqtn plain self moved; do
	echo "== $way"; made "at.$way" 1
	perl -e 'alarm 40; exec @ARGV' "$U/Contents/MacOS/updater" "$way" "$W/at.$way" 2>&1; s=$?; [ $s = 0 ] || echo "  the updater ended with $s"
	echo "  the version in place: $(cat "at.$way/New.app/Contents/Resources/version")"
	perl -e 'alarm 25; exec @ARGV' open -n "at.$way/New.app" --args "$W/$way.ran" > said 2>&1; s=$?
	for _ in 1 2 3 4 5 6 7 8; do [ -e "$way.ran" ] && break; sleep 1; done; sleep 2
	echo "  open's status $s, $([ -e "$way.ran" ] && echo "it ran" || echo "it didn't run"), $(pgrep -f "$W/at.$way/New.app/|/New.app/Contents/MacOS/New $W/$way" > /dev/null && echo "running 2 s later" || echo "not running") $(grep -o 'error -[0-9]*' said | head -1)"
	sed "s#$W#…#g; s/^/  open said: /" said
	pkill -f "/New.app/Contents/MacOS/New $W/$way"
	perl -e 'alarm 6; exec @ARGV or print "$!\n"' "$W/at.$way/New.app/Contents/MacOS/New" "$W/$way.direct" > direct 2> /dev/null &
	sleep 4; echo "  started by its path: $([ -e "$way.direct" ] && echo "it ran" || echo "it didn't run") $(cat direct)"; pkill -f "/New.app/Contents/MacOS/New $W/$way"; wait 2> /dev/null
done
