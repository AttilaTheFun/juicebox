#!/bin/bash
# What the system says of the program that answers for another one, when its file is opened for writing or changed, and when it has ended
# (program-answered.c), line by line as on a Mac (program-answered.mac.txt is this script's output on macOS 27.0.1). In macOS:
#   juicebox-ci run --timeout 60 -- tools/calls/program-answered.sh     compares, and exits with 0 when every line is the Mac's
#   tools/calls/program-answered.sh --print                             prints its lines instead
here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d /tmp/program-answered.XXXXXX) && W=$(cd "$W" && pwd -P) && cd "$W" || exit 2; trap 'cd /; rm -rf "$W"' EXIT
xcrun clang -Wno-deprecated-declarations -o first "$here/program-answered.c" && cp first second || exit 2
for p in first second; do
	echo "<plist version=\"1.0\"><dict><key>com.apple.security.$p</key><true/></dict></plist>" > $p.plist
	codesign -s - -f -i "dev.juicebox.$p" --entitlements $p.plist $p 2> /dev/null || { echo "$p isn't signed"; exit 2; }
done
for n in 00 01 02 03 10 11 12 13; do cp first first.$n; done
./first "$W/first" "$W/second" > all.txt 2>&1
[ "$1" != --print ] || { cat all.txt; exit 0; }
diff "$here/program-answered.mac.txt" all.txt && echo "ok    the program that answers for another: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac"
