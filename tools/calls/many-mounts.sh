#!/bin/bash
# many-mounts.sh (Linux side, root): a container with many mounts of its own still has macOS' root in its mount table.
# getfsstat looked at the first 48 mounts only. The root comes after the container's own, so with 60 more before it "/"
# had no entry, no path had a volume, and loginwindow stopped before it logged in. Boots anew, among mounts of its own.
# And what a container mounts over parts of macOS' /proc isn't listed: macOS took each for a volume, and no Dock came.
[ -n "$1" ] || { juicebox-ci down; exec unshare --mount --propagation private "$0" inside; }
d=$(mktemp -d); trap 'juicebox-ci down' EXIT
for i in $(seq 60); do mkdir "$d/$i" && mount --bind "$d/$i" "$d/$i" || exit 2; done
juicebox-ci up || exit 1
table=$(juicebox-ci run --timeout 60 -- /sbin/mount); echo "$table" | head -3
[ "$(echo "$table" | grep -c '^/dev/disk3s1s1 on / ')" = 1 ] || { echo "WRONG: no entry for / ($(wc -l < /proc/self/mounts) mounts in the container)"; exit 1; }
launchd=$(pgrep -o -f '^/sbin/launchd'); prefix=${DPREFIX:-$HOME/.macos-prefix}
nsenter -t "$launchd" -m mount -t tmpfs -o ro cover "$prefix/proc/fs" || exit 2
covered=$(juicebox-ci run --timeout 60 -- /sbin/mount | grep -c ' on /proc') # (none, or "0")
[ "$covered" = 0 ] || { echo "WRONG: $covered mounts of /proc are listed"; exit 1; }
[ "$(echo "$table" | wc -l)" -lt 12 ] || { echo "WRONG: the container's own mounts are listed"; exit 1; }
juicebox-ci run --timeout 90 -- /bin/bash -c 'for i in $(seq 60); do pgrep -qx Dock && exit 0; sleep 1; done; echo "WRONG: no login after 60 s"; exit 1' && echo "ok    / is in the table, and the user is logged in"
