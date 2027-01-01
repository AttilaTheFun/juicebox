#!/bin/bash
# What the system says of a running program whose file is written to or moved (program-kept.c), line by line as on a Mac
# (program-kept.mac.txt is this script's output on macOS 27.0.1). In macOS:
#   juicebox-ci run --timeout 120 -- tools/calls/program-kept.sh        compares, and exits with 0 when every line is the Mac's
#   tools/calls/program-kept.sh --print                                 prints its lines instead
#   tools/calls/program-kept.sh --simulator <a booted one> [--print]    for a simulator's program (program-kept-simulator.mac.txt)
here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d /tmp/program-kept.XXXXXX) && W=$(cd "$W" && pwd -P) && cd "$W" || exit 2; trap 'cd /; rm -rf "$W"' EXIT
list() { printf '<plist version="1.0"><dict><key>com.apple.security.%s</key><true/></dict></plist>\n' "$1" > "$1.plist"; }
sign() { codesign -s - -f -i "dev.juicebox.$1" ${2:+--entitlements "$2.plist"} "$1" 2> /dev/null || { echo "$1 isn't signed"; exit 2; }; }
list first; list second; list section
xcrun clang -o ask "$here/program-kept.c" && cp ask first && cp ask second && sign first first && sign second second || exit 2
if [ "$1" = --simulator ]; then
	sim=$2; sdk=$(xcrun --sdk iphonesimulator --show-sdk-path) || exit 2
	for p in plain section-alone section-too; do
		xcrun clang -target arm64-apple-ios27.0-simulator -isysroot "$sdk" $([ $p = plain ] || echo -Wl,-sectcreate,__TEXT,__entitlements,section.plist) -o $p "$here/program-kept.c" || exit 2
		case $p in section-too) sign $p first ;; *) sign $p ;; esac
		echo "== a simulator's program: $p"
		mkfifo in.$p; xcrun simctl spawn "$sim" "$W/$p" wait < in.$p > out.$p 2>&1 & exec 3> in.$p
		for i in $(seq 300); do grep -q ^process out.$p && break; sleep 0.1; done
		grep -v ^process out.$p; ./ask ask "$(sed -n 's/^process //p' out.$p)"; exec 3>&-; wait
	done > all.txt
	mac=program-kept-simulator.mac.txt; shift 2
else
	{
	while read -r what; do
		rm -rf run; mkdir run; cp first run/first; echo "== $what"; run/first "$what" "$W/second"; echo "  status $?"
	done <<-'END'
	the other program's contents
	its own contents again
	one byte of its text
	a name in its entitlements
	a byte after its end
	nothing, opened to write
	its times
	its rights
	its name
	the other program put in its place
	removed
	END
	for p in section-alone section-too; do
		xcrun clang -Wl,-sectcreate,__TEXT,__entitlements,section.plist -o $p "$here/program-kept.c" || exit 2
		case $p in section-too) sign $p first ;; *) sign $p ;; esac
		echo "== a section with entitlements: $p"; ./$p wait < /dev/null | grep -v ^process
	done
	} > all.txt 2>&1
	mac=program-kept.mac.txt
fi
[ "$1" != --print ] || { cat all.txt; exit 0; }
diff "$here/$mac" all.txt && echo "ok    a program's own file: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac"
