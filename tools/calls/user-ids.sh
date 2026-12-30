#!/bin/bash
# Who a program may become (setuid and its like) and who a thread may be for a while (pthread_setugid_np), line by line as on
# a Mac: user-ids.mac.txt is the same script's output on macOS 27.0.1. Run in macOS, as the user that sudo asks nothing:
#   juicebox-ci run -- tools/calls/user-ids.sh          compares; exit status 0 when every line is the Mac's
#   tools/calls/user-ids.sh print > user-ids.mac.txt    on a Mac
here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d /tmp/user-ids.XXXXXX); trap 'rm -rf "$work"' EXIT; chmod 755 "$work"
for t in user-ids thread-ids; do xcrun clang -O1 -Wno-deprecated-declarations -o "$work/$t" "$here/$t.c" || exit 100; done
all() {
	echo "== user-ids as root"; sudo -n "$work/user-ids"
	echo "== thread-ids as root"; sudo -n "$work/thread-ids"
	echo "== thread-ids as a user"; "$work/thread-ids"
}
cd /
if [ "$1" = print ]; then all; exit; fi
all > "$work/here.txt" 2>&1
if diff "$here/user-ids.mac.txt" "$work/here.txt"; then echo "ok    $(grep -c . "$work/here.txt") lines, all of them the Mac's"; else echo "WRONG: < a Mac, > here"; exit 1; fi
