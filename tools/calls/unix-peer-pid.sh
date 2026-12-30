#!/bin/bash
# Which process a Unix socket names at its other end (unix-peer-pid.c), line by line as on a Mac: unix-peer-pid.mac.txt is the
# same script's output on macOS 27.0.1. juicebox refuses some of what a Mac answers, where Linux doesn't confirm it; which
# lines those are is in unix-peer-pid.here.txt. Run in macOS, as the user that sudo asks nothing:
#   juicebox-ci run -- tools/calls/unix-peer-pid.sh              compares; exit status 0 when every line is the one in
#                                                                here.txt, that one differs from the Mac's only by refusing,
#                                                                and a forged record is refused (unix-peer-forged.c)
#   tools/calls/unix-peer-pid.sh print > unix-peer-pid.mac.txt   on a Mac (or here, for here.txt)
here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d /tmp/unix-peer-pid-test.XXXXXX); trap 'rm -rf "$work"' EXIT; chmod 755 "$work"; bad=0
for p in unix-peer-pid unix-peer-forged; do xcrun clang -O1 -Wno-deprecated-declarations -o "$work/$p" "$here/$p.c" || exit 100; done
cd /
if [ "$1" = print ]; then sudo -n "$work/unix-peer-pid" 2>&1; exit; fi
sudo -n "$work/unix-peer-pid" > "$work/here.txt" 2>&1
diff "$here/unix-peer-pid.here.txt" "$work/here.txt" || { echo "WRONG: < here.txt, > here"; bad=1; }
# (each answer of a line on its own: the Mac's, or refused)
paste -d '\n' "$here/unix-peer-pid.mac.txt" "$work/here.txt" | awk -v no='Operation not supported on socket' '
	NR % 2 { mac = $0; next }
	$0 == mac { same++; next }
	{ n = split(mac, a, ", "); m = split($0, b, ", "); ok = n == m; for (i = 1; ok && i <= n; i++) if (a[i] != b[i] && b[i] != no && b[i] !~ (": " no "$") && $0 !~ /room for [0-9]+: -1 Operation not supported/) ok = 0
	  if (ok) refused++; else { print "WRONG: a Mac:", mac; print "        here:", $0; bad = 1 } }
	END { print (bad ? "WRONG" : "ok   "), same, "lines are the Mac'"'"'s,", refused, "refuse something that a Mac answers"; exit bad }' || bad=1
sudo -n "$work/unix-peer-forged" || bad=1
exit $bad
