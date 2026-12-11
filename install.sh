#!/bin/bash
# juicebox's Darling: Darling built from AttilaTheFun's forks at the commit build-darling.sh pins (juicebox's changes
# to it are commits there: docs/darling-forks.md) and mtlvk (mtlvk/, on AttilaTheFun/metal2vulkan), then applehost
# (build-applehost.sh), the kernel side of an Apple process, which is juicebox's own.
#   install.sh [darling checkout, default ~/darling-juicebox]
# Until 698e03a004b9 this script made juicebox's changes itself, by editing a checkout agent-sim's setup had made (and
# patch-crash.py, patch-guest-safety.py, patch-tracing.py, patch-pid-reuse.py and patch-kernel.py beside it): what
# each change is for is said there, in the commits that made them, and in the docs.
set -e
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
D=${1:-$HOME/darling-juicebox}
bash "$HERE/build-darling.sh" "$D"
# (Darling's launcher is set-user-ID root, as its own install would make it on a machine with setcap)
chmod 4755 /usr/local/bin/darling
bash "$HERE/build-applehost.sh" "$D"
ls -la /usr/local/libexec/darling/usr/lib/dyld /usr/local/libexec/darling/usr/libexec/darling/mldr
