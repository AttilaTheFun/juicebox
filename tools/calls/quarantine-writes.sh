#!/bin/bash
# Which files get a quarantine flag (quarantine-writes.c), what macOS' own tools do with it, and whether a flagged app opens;
# quarantine-writes.mac.txt is its output on macOS 27.0.1, and quarantine.sh compares. In macOS, in a desktop session.
# Everything it makes is in one folder under the home folder, and a container and an app of its own.
here=$(cd "$(dirname "$0")" && pwd); id=dev.juicebox.quarantine-writes
work=$(mktemp -d "$HOME/quarantine-writes.XXXXXX"); trap 'pkill -f "$work/" ; rm -rf "$work"' EXIT; cd "$work" || exit 100
xcrun clang -O1 -w -o plain "$here/quarantine-writes.c" || exit 100
printf '%s' "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleIdentifier</key><string>$id</string><key>CFBundleName</key><string>quarantine-writes</string></dict></plist>" > embedded.plist
printf '%s' '<?xml version="1.0"?><plist version="1.0"><dict><key>com.apple.security.app-sandbox</key><true/></dict></plist>' > sandbox.plist
xcrun clang -O1 -w -Wl,-sectcreate,__TEXT,__info_plist,embedded.plist -o sandboxed "$here/quarantine-writes.c" && codesign -f -s - -i "$id" --entitlements sandbox.plist sandboxed 2> /dev/null || exit 100
limit() { local s=$1; shift; perl -e 'alarm shift; exec @ARGV' "$s" "$@"; }
flag() { local f; f=$(xattr -p com.apple.quarantine "$2" 2> /dev/null) && f="$(cut -d';' -f1 <<< "$f") by $(cut -d';' -f3 <<< "$f")" || f="no flag"; echo "  $1: $f"; }
app() { # an app that leaves a mark when it runs
	mkdir -p "$1/Contents/MacOS"; cp app "$1/Contents/MacOS/app"
	printf '%s' "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleExecutable</key><string>app</string><key>CFBundleIdentifier</key><string>$id.$2</string><key>CFBundlePackageType</key><string>APPL</string><key>LSUIElement</key><true/></dict></plist>" > "$1/Contents/Info.plist"
	codesign -f -s - "$1" 2> /dev/null
}
all() {
	echo "== the calls that set a flag"; ./plain set "$work/set"
	echo "== a program without a flag"; ./plain as 0 "$work/none"
	for f in 1 2 3 4 6 83; do echo "== a program with the flag $f"; ./plain as $f "$work/as$f"; done
	echo "== a sandboxed program, in its container"; limit 30 ./sandboxed write "$HOME/Library/Containers/$id/Data/tmp/$$"; echo "  status $?"
	echo "== macOS' own tools, on a flagged archive"
	mkdir box; echo text > box/file; cp plain box/program; ditto -c -k --keepParent box box.zip; tar czf box.tgz box; xattr -w com.apple.quarantine '0083;65000000;Safari;' box.zip; xattr -w com.apple.quarantine '0083;65000000;Safari;' box.tgz
	mkdir d u t; ditto -x -k box.zip d; flag "ditto, a file" d/box/file; flag "ditto, a program" d/box/program; flag "ditto, a folder" d/box
	unzip -q box.zip -d u; flag "unzip, a file" u/box/file; tar xzf box.tgz -C t; flag "tar, a file" t/box/file
	cp box.zip c1; flag "cp" c1; cp -p box.zip c2; flag "cp -p" c2; cp -c box.zip c3; flag "cp -c" c3; mv c1 c4; flag "mv" c4; cat box.zip > c5; flag "cat" c5; ditto box.zip c6; flag "ditto" c6
	echo "== a flagged program, started by hand"
	cp plain flagged-program; xattr -w com.apple.quarantine '0083;65000000;Safari;' flagged-program; { limit 20 ./flagged-program own; } 2> /dev/null; echo "  status $?"
	echo "== opening an app"
	printf '%s' '#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
int main(int n, char **a) { char p[4096]; snprintf(p, sizeof p, "%s.ran", a[0]); if (n > 1 && a[1][0] == 0x2f) snprintf(p, sizeof p, "%s", a[1]); close(open(p, O_CREAT | O_WRONLY, 0644)); sleep(3); return 0; }' > app.c; xcrun clang -o app app.c || exit 100
	for f in none 0083 0081 0001 00c3 0002 0006; do
		app "$f.app" "app$f"; [ $f = none ] || xattr -r -w com.apple.quarantine "$f;65000000;Safari;" "$f.app"
		limit 8 open -n "$f.app" --args "$work/$f.ran" > open.txt 2>&1; s=$?; for _ in 1 2 3 4 5 6; do [ -e "$f.ran" ] && break; sleep 1; done
		echo "  flag $f: open's status $s, $([ -e "$f.ran" ] && echo "it ran" || echo "it didn't run")$(grep -o 'error -[0-9]*\|Error=[^,}]*Code=[-0-9]*\|Code=[-0-9]*' open.txt | sort -u | tr '\n' ' ' | sed 's/^/, /; s/ $//')"; flag "its flag then" "$f.app"
		pkill -f "$work/$f.app/"
	done
	echo "== Gatekeeper"; spctl --status 2>&1 | sed 's/^/  /'
}
all 2>&1
