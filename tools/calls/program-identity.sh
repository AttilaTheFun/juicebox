#!/bin/bash
# Which program the system takes a process for (program-identity.c), line by line as on a Mac (program-identity.mac.txt is this
# script's output on macOS 27.0.1). In macOS:
#   juicebox-ci run --timeout 120 -- tools/calls/program-identity.sh        compares, and exits with 0 when every line is the Mac's
#   tools/calls/program-identity.sh --print                                 prints its lines instead
here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d /tmp/program-identity.XXXXXX) && W=$(cd "$W" && pwd -P) && cd "$W" || exit 2; trap 'cd /; rm -rf "$W"' EXIT
mkdir deep
for name in one two; do
	xcrun clang -DPROGRAM="\"$name\"" -framework CoreFoundation -framework Security -o $name "$here/program-identity.c" || exit 2
	case $name in one) right=allow-jit ;; two) right=allow-unsigned-executable-memory ;; esac
	printf '<plist version="1.0"><dict><key>com.apple.security.cs.%s</key><true/></dict></plist>\n' $right > $name.plist
	codesign -s - -f -i dev.juicebox.$name --entitlements $name.plist $name 2> /dev/null || exit 2
done
xcrun clang -framework CoreFoundation -framework Security -o ask "$here/program-identity.c" || exit 2
./ask > all.txt 2>&1; echo "status $?" >> all.txt
[ "$1" != --print ] || { cat all.txt; exit 0; }
diff "$here/program-identity.mac.txt" all.txt && echo "ok    program identity: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac"
