#!/bin/bash
# In macOS, with a simulator booted: a simulator's program has the simulator's shared cache and none of the Mac's
# (simulator-cache.c), and so `sample` names the functions of SpringBoard and backboardd, which go on afterwards.
# simulator-cache.mac.txt is its output on macOS 27.0.1; --print only says its lines.
here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d /tmp/simulator-cache.XXXXXX); trap 'rm -rf "$W"' EXIT
xcrun --sdk iphonesimulator clang -target arm64-apple-ios27.0-simulator -o "$W/p" "$here/simulator-cache.c" || exit 2
{ xcrun simctl spawn booted "$W/p"
for n in SpringBoard backboardd; do
	p=$(pgrep -x $n | head -1); sample "$p" 1 -file "$W/$n" > /dev/null 2>&1; s=$?
	echo "sample $n: ends with $s, names its functions: $(grep -qE "start_sim +\(in dyld_sim\)" "$W/$n" && echo yes || echo no), it goes on: $(ps -o stat= -p "$p" | grep -q '^[SR]' && echo yes || echo no)"
done; } > "$W/lines"
[ "${1:-}" != --print ] || { cat "$W/lines"; exit 0; }
diff "$here/simulator-cache.mac.txt" "$W/lines" && echo "ok    a simulator's shared cache: $(wc -l < "$W/lines" | tr -d ' ') lines, all as on a Mac"
