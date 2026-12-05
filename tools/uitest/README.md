# A UI test to run in the container

A one-screen app (a count and a button) and an XCUITest that taps the button three times, checks the count and keeps
two screenshots. It passes on a Mac VM in about nine seconds, and is what `xcodebuild test` was brought up with in the
container (2026-12-05).

```sh
xcodebuild test -project Counter.xcodeproj -scheme CounterUITests \
    -destination 'platform=iOS Simulator,name=iPhone 17' \
    -derivedDataPath dd -resultBundlePath out.xcresult
xcrun xcresulttool export attachments --path out.xcresult --output-path shots
```

While a test runs, `out.xcresult/Staging/**/Session-*.log` says what xcodebuild and the runner are doing (after it,
`xcrun xcresulttool export diagnostics`). What stood in the way in the container, in order, is in the comments of
applehost.c (`security.mac.amfi.developer_mode_status`, `program_of`, csops operation 10, `executable_boothash`), patch-kernel.py
(`F_SETNOSIGPIPE`) and install.sh (libkqueue's never-connected socket; a process's exit status for a watcher that is
not its parent).

In the container (2026-12-05, software rendering) the whole command takes about 40 s with the simulator already
booted and the project built, the test itself 17 s; `** TEST SUCCEEDED **`, and the two screenshots come out of the
result bundle.
