#!/bin/bash
# `juicebox-ci down` ends a boot also when one of its programs is suspended by another that holds on to it (suspender-ended.c).
# Run on Linux, beside a boot; leaves a new one behind.
set -uo pipefail
juicebox-ci run --root --timeout 120 -- /bin/bash -c 'xcrun clang -O1 -o /tmp/suspender-ended "$1" && /tmp/suspender-ended hold' hold "$(dirname "$0")/suspender-ended.c" || exit 1
timeout 60 juicebox-ci down || { echo "down ended with $?"; exit 1; }
juicebox-ci up > /dev/null && echo "ok    down with a suspended program"
