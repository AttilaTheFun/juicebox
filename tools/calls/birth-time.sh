#!/bin/bash
# A file's birth time line by line as on a Mac (birth-time.mac.txt is birth-time.c's output on macOS 27.0.1): in the home folder, in /tmp and,
# where it may be written to, in the checkout, whose files are the machine's own (there without ditto, which clones nothing there). In macOS:
#   juicebox-ci run --timeout 120 -- tools/calls/birth-time.sh       compares, and exits with 0 when every line is the Mac's
here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d /tmp/birth-time.XXXXXX) || exit 2; H=$(mktemp -d "$HOME/birth-time.XXXXXX") || exit 2; O=$(mktemp -d "$here/birth-time.XXXXXX" 2> /dev/null); trap 'rm -rf "$W" "$H" $O' EXIT
xcrun clang -Wall -o "$W/birth-time" "$here/birth-time.c" || exit 2
wrong=0
for folder in "$H" "$W" $O; do
	mkdir "$folder/files"; "$W/birth-time" "$folder/files" > "$W/lines"; skip=none; [ "$folder" != "$O" ] || skip=ditto
	diff <(grep -v "$skip" "$here/birth-time.mac.txt") <(grep -v "$skip" "$W/lines") && echo "ok    birth times in ${folder%/*}: $(grep -vc "^==\|$skip" "$W/lines") lines, all as on a Mac" || wrong=1
done
exit $wrong
