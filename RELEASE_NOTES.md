# Release notes

What a container made from each tag does, for someone who leases the prebuilt image. Behaviour only: how it works
inside is in README.md and the sources.

## v0.1.0 (2026-12-08): the first prebuilt image

Nimbus image `juicebox` (`local/juicebox:1`). Private: it contains Apple's software and is not to be redistributed.

**What you get.** A Linux container (arm64) in which Apple's macOS 27 userland runs: launchd as the first process,
a logged-in user `tester` (password `tester`, an administrator), Xcode 27.2 (27B52) at `/Applications/Xcode.app`,
the iOS 27.2 simulator runtime with an "iPhone 17" device that has been booted once, and Xcode's Metal toolchain at
`/Library/Developer/Toolchains/Metal.xctoolchain`. Xcode's licence is accepted.

**Leasing and booting.** Lease with 8 CPUs, 16 GB of memory and a disk of 120 GB. Then:

```sh
cd /root/juicebox && bash boot.sh /root/macos2/root /sbin/launchd <seconds>
```

One boot at a time; it ends when the seconds are up and prints what the first process wrote. What you want run goes
in `/root/macos2/root/private/var/db/agent-sim-run.sh` before the boot: it runs once, as root, about 15 seconds in;
its output is `/tmp/agent-sim-run.out` in the lease, and inside the container a path below `/Volumes/SystemRoot` is
the lease's own file system (so `/Volumes/SystemRoot/root/out.txt` is `/root/out.txt` outside). Run things as the
user with `launchctl asuser 501 sudo -u tester -H ...`. `/root/check-run.sh` in the image is a working example.
A script with no desktop and no daemons: `bash run-init.sh /root/macos2/root <script> [seconds]`.

**What works**

- Xcode's command-line tools with `DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`: clang, swiftc, ld,
  libtool, codesign, actool, ibtool, momc, xcrun, xcodebuild (build, test and UI test of an iOS app in the
  simulator). Bazel's macOS build runs and builds iOS apps (it is not in the image: put it in `/usr/local/bin`).
- The Metal compiler, called by path (`usr/bin/metal`, `usr/bin/metallib` in the toolchain above; `xcrun metal` does
  not find it). With `SDKROOT` set, a `.metallib` is byte for byte what a Mac makes.
- The iOS simulator: `simctl boot "iPhone 17"` reaches the home screen in about two to three minutes; apps launch;
  `simctl io booted screenshot` works. Settings and Safari match a Mac VM's screenshots to within two levels a
  channel; the home screen to 87% (the Maps widget differs).
- Processor count: `hw.ncpu` is the number of processors the lease may use.

**How fast.** Compiling is as fast as in a Mac VM with the same processors and memory. Starting a process is not:
about 9 ms for the smallest program against 2 ms on a Mac, so builds made of many short processes (a sandboxed
Bazel build) take about a quarter longer than in a Mac VM of the same size.

**Known limits**

- Graphics are drawn in software: there is no GPU.
- `lldb` cannot start or attach to a process ("cannot get permission to debug processes").
- If `/root/.macos-prefix` (the writable layer) is deleted for a clean system, the first boot afterwards ends by
  itself after about 80 seconds. Boot again; then accept Xcode's licence again (`xcodebuild -license accept`).
- A boot is ended by stopping its processes, not by an orderly shutdown.
- A simulator app is fully drawn about 5 to 7 seconds after `simctl launch` (Settings: 7.3 s on its first launch,
  5.3 s on its second; Safari: 5.7 and 4.7 s). A Nimbus Mac VM takes 3.4 to 4.4 s for Settings, measured the same
  way. `simctl launch` itself answers in half a second, and the app's launch screen is up within two.
- Creating many files in one very large directory is several times slower than on a Mac.
