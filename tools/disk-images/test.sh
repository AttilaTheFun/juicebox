#!/bin/bash
# The volumes of disk images, good and damaged (test.swift), on Linux: tools/disk-images/test.sh [rounds of random damage, 4 times: 250]
# Each run has 2 GB of memory and a minute.
here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; SWIFTC=${SWIFTC:-$(command -v swiftc || echo /opt/swift/usr/bin/swiftc)}
cp "$here/test.swift" "$work/main.swift" && "$SWIFTC" -swift-version 5 -O -static-stdlib -o "$work/test" "$work/main.swift" "$here/../../disk-images/HFSVolume.swift" || exit 2
ulimit -v 2097152; timeout 60 "$work/test"; bad=$?
runs=(); for seed in 1 2 3 4; do timeout 60 "$work/test" "${1:-250}" $seed & runs+=($!); done
for run in "${runs[@]}"; do wait "$run" || { echo "WRONG random damage: status $?"; bad=1; }; done
exit $bad
