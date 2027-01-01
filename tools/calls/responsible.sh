#!/bin/bash
# Which process answers for a program (responsible.c), and the rights a program gets from it: started from this shell,
# by launchd, and opened as an app. Its lines are the same on a Mac: compared with responsible.mac.txt (--print: only said).
# --take-away: what such a program may still do once a right is taken from the shell (responsible-taken.mac.txt).
set -u
here=$(cd "$(dirname "$0")" && pwd) work=$(mktemp -d /tmp/responsible.XXXXXX)
trap 'rm -rf "$work"' EXIT
# (from a file that is written, then moved: the program is waited for)
say() { for _ in $(seq 100); do [ -s "$2" ] && break; sleep 0.2; done
	read -r ax post listen screen self < "$2" || ax=
	echo "$1: accessibility ${ax:-?}, posting events ${post:-?}, watching events ${listen:-?}, the screen ${screen:-?}, answers for itself ${self:-?}"; }
take_away() { # (the rights of this shell itself: last in a boot, which makes them anew when it starts)
	xcrun clang -Wno-deprecated-declarations -O1 -framework ApplicationServices -o "$work/answers" "$here/responsible.c" || exit 1
	for right in Accessibility PostEvent ListenEvent ScreenCapture; do
		sudo -n /usr/bin/tccutil reset $right > /dev/null || echo "$right could not be taken away"
		"$work/answers" rights > "$work/without"
		say "a program from this shell without $right" "$work/without" | sed 's/, answers for itself.*//'
	done; }
if [ "${1:-}" = --take-away ]; then
	take_away > "$work/lines"; diff "$here/responsible-taken.mac.txt" "$work/lines" && echo "as on a Mac: $(wc -l < "$work/lines" | tr -d ' ') lines"; exit
fi
{
	mkdir -p "$work/Answers.app/Contents/MacOS"
	cat > "$work/Answers.app/Contents/Info.plist" <<'P'
<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>CFBundleIdentifier</key><string>dev.juicebox.answers</string>
<key>CFBundleExecutable</key><string>answers</string><key>CFBundlePackageType</key><string>APPL</string><key>LSUIElement</key><true/></dict></plist>
P
	xcrun clang -Wno-deprecated-declarations -O1 -framework ApplicationServices -o "$work/answers" "$here/responsible.c" || exit 1
	cp "$work/answers" "$work/Answers.app/Contents/MacOS/answers" && codesign -s - "$work/Answers.app" 2> /dev/null
	"$work/answers"
	/usr/bin/open -n "$work/Answers.app" --args rights-to "$work/opened"
	say "an app that was opened" "$work/opened"
	"$work/Answers.app/Contents/MacOS/answers" rights-to "$work/run"
	say "the same app's program from this shell" "$work/run"
	cp -R "$work/Answers.app" "$work/Boxed.app"
	/usr/bin/plutil -replace CFBundleIdentifier -string dev.juicebox.answers-boxed "$work/Boxed.app/Contents/Info.plist"
	echo '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>com.apple.security.app-sandbox</key><true/></dict></plist>' > "$work/box.plist"
	codesign -f -s - --entitlements "$work/box.plist" "$work/Boxed.app" 2> /dev/null
	"$work/Boxed.app/Contents/MacOS/answers" rights > "$work/boxed"
	say "an app in the App Sandbox, from this shell" "$work/boxed"
	label=dev.juicebox.answers.$$
	/bin/launchctl submit -l "$label" -- "$work/answers" rights-to "$work/job"
	say "a program launchd started" "$work/job"
	/bin/launchctl remove "$label"
} > "$work/lines" 2>&1
if [ "${1:-}" = --print ]; then cat "$work/lines"; exit; fi
diff "$here/responsible.mac.txt" "$work/lines" && echo "as on a Mac: $(wc -l < "$work/lines" | tr -d ' ') lines"
