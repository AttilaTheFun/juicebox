#!/bin/bash
# Quarantine line by line as on a Mac (each *.mac.txt is the same program's output on macOS 27.0.1): which files get a flag,
# who may change one, and what a flagged program, app, script or library may do. In macOS, in a desktop session:
#   juicebox-ci run --timeout 360 -- tools/calls/quarantine.sh [own|writes|more|updater|first|bundle ...]
# Exit status 0 when every line is the Mac's, but for three kinds, which are counted: juicebox doesn't start something that a
# Mac starts or asks about, and a link, pipe or socket has no flag (Linux keeps no attributes of ours on those);
# and a view that is in use is refused to a user who unmounts it as "not permitted", where a Mac says "busy" first.
here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d /tmp/quarantine-test.XXXXXX); trap 'rm -rf "$work"' EXIT; bad=0
[ $# -gt 0 ] || set -- own writes more updater first bundle
run() { case $1 in own) xcrun clang -O1 -w -o "$work/own" "$here/quarantine-own.c" && "$work/own" ;; *) "$here/quarantine-$1.sh" ;; esac; }
for part; do run "$part" 2>&1 | grep -v "line [0-9]*: *[0-9]* \(Alarm clock\|Terminated\)" > "$work/$part.txt" & done; wait # (bash's notes on what the tests end)
for part; do
	# (what `open` says where it fails isn't compared)
	grep -v "^  open said" "$here/quarantine-$part.mac.txt" > "$work/$part.mac"; grep -v "^  open said" "$work/$part.txt" > "$work/$part.here"
	paste -d '\n' "$work/$part.mac" "$work/$part.here" | awk -v part="$part" '
		NR % 2 { mac = $0; next }
		$0 == mac { same++; next }
		$0 ~ /^  a (new link|new pipe|socket): no flag$/ && substr(mac, 1, index($0, ":")) == substr($0, 1, index($0, ":")) { bare++; next }
		$0 ~ /open.s status [0-9]+, it didn.t run/ && mac ~ /open.s status/ && substr(mac, 1, index(mac, "open")) == substr($0, 1, index($0, "open")) { shut++; next }
		mac == "  Resource busy" && $0 == "  Operation not permitted" { busy++; next }
		{ print "WRONG: a Mac:", mac; print "        here:", $0; bad = 1 }
		END { printf "%s %s: %d lines, %d of them the Mac'"'"'s, %d where nothing starts either but `open` answers otherwise, or a Mac starts it, %d without a flag as Linux keeps none there, %d refused in other words\n", (bad ? "WRONG" : "ok   "), part, NR / 2, same, shut, bare, busy; exit bad }' || bad=1
done
exit $bad
