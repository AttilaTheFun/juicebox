#!/bin/bash
# Mapping the memory of suspended programs (suspended-memory.c) and of programs that end meanwhile (mapped-as-it-ends.c). The server
# waits for a suspended program's threads to stop; for one that hasn't after a second it gives a copy instead and says so in its log:
# those are counted here, so that a run which is only right because of them is seen. Run on Linux, from the checkout, beside a boot.
#   tools/calls/suspended-memory.sh [rounds]
set -uo pipefail
here=$(dirname "$0"); log=${DPREFIX:-$HOME/.macos-prefix}/private/var/log/dserver.log
copies() { grep -ac "hasn't stopped after a second: its memory" "$log"; }
before=$(copies); result=0
for test in suspended-memory mapped-as-it-ends; do
	juicebox-ci run --root --timeout 120 -- /bin/bash -c 'xcrun clang -O1 -o "/tmp/$1" "$2/$1.c" && "/tmp/$1" $3' run "$test" "$here" "$([ $test = suspended-memory ] && echo "${1:-10000}")" || result=1
done
copied=$(($(copies) - before))
[ -r "$log" ] && [ $copied -le 5 ] || { echo "BAD  $copied mappings were given as copies, as a thread hadn't stopped (5 at most)"; exit 1; }
echo "ok   $copied mappings were given as copies, as a thread hadn't stopped"
exit $result
