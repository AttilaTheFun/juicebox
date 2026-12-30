#!/bin/bash
# Who a Unix socket names as its other end (unix-peer.c), line by line as on a Mac: unix-peer.mac.txt is the same script's
# output on macOS 27.0.1. Run in macOS, as the user that sudo asks nothing:
#   juicebox-ci run -- tools/calls/unix-peer.sh          compares; exit status 0 when every line is the Mac's
#   tools/calls/unix-peer.sh print > unix-peer.mac.txt   on a Mac
# Not covered: a container that may not call setgroups. There the user is asked for afterwards, by the process's ID: one that
# changed its user since, or whose ID was given out again, can be named wrongly.
here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d /tmp/unix-peer-test.XXXXXX); trap 'rm -rf "$work"' EXIT; chmod 755 "$work"
xcrun clang -O1 -Wno-deprecated-declarations -o "$work/unix-peer" "$here/unix-peer.c" || exit 100
cd /
if [ "$1" = print ]; then sudo -n "$work/unix-peer" 2>&1; exit; fi
sudo -n "$work/unix-peer" > "$work/here.txt" 2>&1
if diff "$here/unix-peer.mac.txt" "$work/here.txt"; then echo "ok    $(grep -c . "$work/here.txt") lines, all of them the Mac's"; else echo "WRONG: < a Mac, > here"; exit 1; fi
