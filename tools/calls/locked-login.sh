#!/bin/bash
# A session whose screen was locked when it ended does not start locked the next time (boot.sh): after a boot with
# macOS' own note of a locked screen in place, the screen can be pictured once the desktop has loaded
# (tools/appkit/screen-capture.swift). Run on Linux, in the checkout; it boots again.
set -uo pipefail
juicebox-ci up || exit 2
juicebox-ci run --root --timeout 60 -- defaults write /Library/Preferences/com.apple.loginwindow autoLoginUserScreenLocked -bool true || exit 2
sleep 3
juicebox-ci down; juicebox-ci up || exit 2
sleep 30
juicebox-ci run --timeout 240 -- /bin/bash -c 'xcrun swiftc -O -o /tmp/screen-capture tools/appkit/screen-capture.swift && /tmp/screen-capture'
