#!/bin/bash
# Gatekeeper's service gives a Mac's verdicts (27.0.1), and codesign notices a changed bundle. Run in macOS:
# `juicebox-ci run -- tools/calls/gatekeeper.sh`. Exit status: the number of wrong answers. No network is needed.
# (A Developer ID app, its ticket stapled, gone, or its files changed, was judged beside a Mac VM on 2026-12-28: docs/burndown.md, D1.)
work=$(mktemp -d /tmp/gatekeeper.XXXXXX); trap 'rm -rf "$work"' EXIT; cd "$work" || exit 100
wrong=0
is() { # is <what> <expected status> <expected words> <command...>
	local what=$1 status=$2 words=$3 out got; shift 3
	out=$(perl -e 'alarm 60; exec @ARGV' "$@" 2>&1); got=$?
	if [ $got = "$status" ] && [[ $out == *"$words"* ]]; then echo "ok    $what: $got"; else echo "WRONG $what: $got, $out"; wrong=$((wrong + 1)); fi
}
app() { # an application signed by nobody in particular
	mkdir -p "$1/Contents/MacOS" "$1/Contents/Resources"; cp /tmp/gatekeeper-program "$1/Contents/MacOS/app"; echo text > "$1/Contents/Resources/text.txt"
	printf '%s' '<?xml version="1.0"?><plist version="1.0"><dict><key>CFBundleExecutable</key><string>app</string><key>CFBundleIdentifier</key><string>dev.juicebox.gatekeeper</string><key>CFBundlePackageType</key><string>APPL</string></dict></plist>' > "$1/Contents/Info.plist"
	codesign -f -s - "$1" 2> /dev/null
}
echo 'int main(void) { return 0; }' | xcrun clang -x c -o /tmp/gatekeeper-program - || exit 100
for a in whole changed added removed; do app $a.app; done
echo more >> changed.app/Contents/Resources/text.txt; echo new > added.app/Contents/Resources/new.txt; rm removed.app/Contents/Resources/text.txt
is "the system's own app" 0 "source=Apple System" spctl --assess -vv /System/Applications/Calculator.app
is "an app signed ad hoc" 3 "rejected" spctl --assess -vv whole.app
is "a changed one" 1 "a sealed resource is missing or invalid" spctl --assess -vv changed.app
is "codesign, whole" 0 "" codesign --verify --strict whole.app
is "codesign, a file changed" 1 "a sealed resource is missing or invalid" codesign --verify --strict changed.app
is "codesign, a file added" 1 "a sealed resource is missing or invalid" codesign --verify --strict added.app
is "codesign, a file gone" 1 "a sealed resource is missing or invalid" codesign --verify --strict removed.app
is "ad hoc is no Apple's" 3 "" codesign --verify -R='anchor apple' whole.app
is "the system's own is" 0 "" codesign --verify -R='anchor apple' /bin/ls
exit $wrong
