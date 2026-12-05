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
applehost.c (`security.mac.amfi.developer_mode_status`, `program_of`, csops operation 10), patch-kernel.py
(`F_SETNOSIGPIPE`) and install.sh (libkqueue's never-connected socket).

Still open: after the test's last step the runner waits its full 300 s for "synchronizing with crash reporter", so
a nine-second test takes five and a half minutes.
