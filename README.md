# Juicebox: macOS userland in a Linux container (work in progress)

Apple's own macOS programs (arm64e, from Apple's restore image), with Apple's dyld and Apple's dyld shared cache,
running on arm64 Linux: Darling serves them as their kernel. Nothing of Apple's is in this repository; the root is
made on the machine from Apple's download (`make-root.sh`).

Licence: GPL-3.0 (`LICENSE`), as Darling's, which this builds on. It began as the `macos/` directory of
[agent-sim](https://github.com/AttilaTheFun/agent-sim) (the iOS simulator on arm64 Linux), whose container image and
Darling build it still starts from.

How a process is put together (`applehost.c` has the long version):

- **The kernel side** is an ordinary Darling program, `applehost`, which mldr starts in place of any arm64e program
  in a root that has a baked cache. With it come Darling's dyld, Darling's libSystem and Darling's XNU emulation, all
  above 2^46 in the address space.
- **The Apple side** is the program, Apple's dyld and the dyld cache, unmodified, where a Mac has them. Its system
  calls (`svc #0x80`) are delivered by a seccomp filter as SIGSYS to applehost, which runs them in the emulation and
  answers as XNU does.
- **The cache is baked once** (`dscbake`, 4 s): its pointers fixed up ahead of time, its reads of the thread
  register redirected, so every process maps the same files.
- **Most system calls skip the trap.** The bake also turns the `svc` of libsystem_kernel's stubs into a branch to
  shared code (`direct.bin`, mapped below the cache) that calls applehost's handler as a function: 0.36 us for a
  `getppid` where the trap takes 0.8 and a Mac 0.09. Plain calls only (files, memory, identity: `kDirectCalls` in
  applehost.c); the rest, and every `svc` elsewhere, is a trap as before. A root baked before this has no
  `direct.bin` and runs as it did; bake it again to get it (`dscbake <root>/System/Volumes/Preboot/Cryptexes/OS/
  System/Library/dyld <root>/System/Library/dyld/baked`, keeping the `dyld` file that is there).
  `/private/var/db/applehost-no-direct` turns it off for the processes started while it exists.
- **applehost is one image.** It was a program of Darling's: every start of every program of Apple's began with
  Darling's dyld loading it and the 45 libraries of Darling's libSystem (their fixups, their initializers, their
  calls of the server), half the time of a start. Now Darling's emulation is linked into it (the objects of
  libsystem_kernel and libkqueue as Darling's build made them) with `applehost-libc.c` for the eighty-odd plain
  functions the two took from the rest of libSystem, and mldr loads it as it is. By turns with the old build in one
  boot: 22% less time for a start (645, 705, 722 starts of `true` in 10 s against 570, 538, 510), 3,850 Linux calls
  a start against 5,750, 89 calls of the server against 118; a clean build of Visor 204 and 233 s against 211 and
  236 s, with 228 and 230 s of system CPU against 246 and 240 s. What Darling's dyld and libSystem did for the
  emulation at a start is in `applehost-libc.c`'s last part, with why each piece is there.
  The way back is one line: `APPLEHOST_DYNAMIC=1 bash build-applehost.sh` builds and installs the old one.
  A process spawned to start suspended (`POSIX_SPAWN_START_SUSPENDED`) stops itself before the program's first
  instruction, until whoever spawned it lets it go, and one that is traced already raises SIGTRAP there: Darling's
  dyld did both, and applehost does now, once the server knows where the image list is (whoever holds a process
  stopped at its start asks for that first).
- **`recvmsg` writes nothing behind the caller's buffers.** Linux's control messages are bigger than a Mac's (a
  header of 16 bytes for 12, and `IP_PKTINFO`'s 12 bytes where a program asked for a datagram's destination,
  `IP_RECVDSTADDR`, 4). The emulation gave Linux too little room, Linux cut the message short, and the cut message
  was copied as it stood: 20 bytes into the 16 a program has for a destination. netbiosd's `msghdr` lies right
  behind that buffer, so the pointer to the sender's address became 4 bytes of an IP address, and the address was
  written there: into one of Darling's libraries while those were loaded, into nothing on the one image, where
  netbiosd ended at every boot and was started again. Linux now gets room for what it has to say, and a message
  that does not fit the caller's buffer is left out, as on a Mac (which does not set `MSG_CTRUNC` for it;
  `tools/calls/recv-control.c`). And a place for the sender's address that is not writable memory: a Mac hands
  over the datagram and leaves the address out, with no error; applehost asks Linux whether it is writable
  (`PROCMAP_QUERY`) and makes such a call without the address, where the emulation's own write ended the process
  (`tools/calls/recv-fault.c`). Both programs pass on macOS 27.2 and here.
- **As many processors as the container may use.** `hw.ncpu`, `hw.activecpu` and the commpage said how many
  processors Linux sees, whatever the container's share of them (its cgroup's `cpu.max`) and whichever it is held
  to (`taskset`, a cpuset): 9 in a lease with a share of 8. Bazel, make and Swift's build system start that many
  jobs. `boot.sh` now holds a boot to as many processors as the share, and the count is one more than the highest
  number of the processors a process may run on, as a Mac VM with 6 processors says 6 (`install.sh`, in
  darlingserver's `host_info` and processor list and in mldr's commpage). Not how many there are, because something
  still goes by Linux's number of the processor a thread is on, and is not found yet: with a count of 8 and threads
  on processor 8 the simulator's SpringBoard ended soon after the home screen.
- **Where dyld's list of images is, the server knows from a process's first moment**, as XNU does: applehost reads
  it from dyld's own file as it maps it (the section `__all_image_info`) and tells the server, and passes dyld's
  own later report on. `task_info(TASK_DYLD_INFO)` waits in the server until it has been told; before, Darling's
  dyld told it of Darling's list, and with the one image nothing did (Xcode's actool and Safari in the simulator
  waited for ever).
- **dyld uses the cache's loaders for the system's programs.** The cache holds, for each of the system's programs,
  what dyld would work out at its start (which libraries, what to bind), under the hash of the program's code
  directory. applehost gives each program its own hash (`executable_cdhash`, where the loader's was random), so
  dyld takes them, as on a Mac. `DYLD_PRINT_LOADERS=1 /bin/ls` says which it used;
  `/private/var/db/applehost-no-cdhash` gives the random one back, to compare.
  (These switch files are looked for once a process, in one listing of `/private/var/db`.)

| File | What |
|---|---|
| `runtime/Sources/dscbake/dscbake.c` | the dyld cache as files a Linux process maps as they are |
| `applehost.c`, `build-applehost.sh` | the kernel side of an Apple process |
| `build-darling.sh`, `install.sh` | Darling built from AttilaTheFun's forks at a pinned commit, with juicebox's changes to it as commits there (`docs/darling-forks.md`: which forks, and how to change Darling); mtlvk (`mtlvk/`) on AttilaTheFun/metal2vulkan; then applehost |
| `mtlvk/` | the GPU's host: x86Sim's mtlvk (Metal's work on Vulkan through metal2vulkan), taken in on 2026-12-10 (`mtlvk/NOTICE`) |
| `make-root.sh` | Apple's system volume and cache into a root directory |
| `tools/metal/` | Metal programs that draw, read back and say what they got, for the Mac side and the simulator (its README) |
| `tools/surface-picture.py` | a surface dumped by iokitd (`IOKITD_DUMP_SURFACES`, `IOKITD_DUMP_DISPLAY_ONLY`) as a picture: the composed desktop is the RGBA16Float one of the display's size |
| `tools/image/still-wallpaper.plist` | the logged-in user's wallpaper choice as the default's still picture (the default is a video, decoded and drawn without end here): `build-ci.sh` puts it in the image |
| `tools/stacks.py` | every thread's stack of a Linux process that runs Darling's or Apple's code, with names (gdb for the registers; symbols from the Mach-O images in its memory): `python3 tools/stacks.py <linux pid>`. What a hung program waits in, when `sample` names nothing |
| `make-user.py` | a local user written into such a root (`make-user.py <root> tester tester --admin --autologin --sudo-nopasswd`), logged in at boot where asked, its sudo asking nothing where asked (as a Nimbus Mac VM's runner's) |
| `run-init.sh`, `boot.sh` | a container on that root: a script, or Apple's launchd, as its first process |

## As an unprivileged user in a container (runtime/)

`runtime/` (Swift; `swift build -c release --static-swift-stdlib` gives programs that need only glibc, libstdc++ and
zlib) makes a root from Apple's own files and boots it without root, setuid, FUSE, bash or python3. rules_applejuice
runs it; it runs by hand too:

```sh
applejuice make-root <your macOS restore image>.ipsw <work>       # <work>/root: macOS's root (about 90 s)
unxip <your Xcode>.xip <work>/root/Applications                   # Xcode in it (about 60 s)
applejuice make-user <work>/root tester tester --admin
applejuice up <work>/root --prefix <volume>/prefix --launcher <darling> --state <dir> --jobs tools/harness/disabled-jobs.json
applejuice down <work>/root --prefix <volume>/prefix --launcher <darling> --state <dir>
```

**Requirements in a container.** Apple's launchd runs only as process 1, which takes a PID namespace: `up`'s default
(rootless) mode makes one in a user namespace of its own. Docker's default profile allows neither, so a Docker
container needs two flags, plus a volume for the prefix (it and `<prefix>.workdir` beside it must share a filesystem
that isn't overlayfs), and an init that reaps:

```sh
docker run --init --security-opt seccomp=unconfined --security-opt systempaths=unconfined -v <volume>:<volume> ...
```

In a stock container (no flags), `up --mode nonroot` runs single programs of the root (Xcode's swiftc and actool
among them), not launchd. The root and Xcode are the user's own files: nothing of Apple's is in this repository or
its releases.

## The prebuilt image

Nimbus keeps a prepared container as the image `juicebox`: this repository at a tag, built, with Apple's root,
Xcode 27.2, the iOS 27.2 simulator runtime and Xcode's Metal toolchain already in it, and a user (`tester`).
Lease it with `container_lease {image: "juicebox", disk_gb: 120}` and boot it as below (step 3); nothing has to be
downloaded or copied first.

The name `juicebox` is pinned to a version. Nimbus keeps the two newest versions of an image (`containerLocalVersions`),
so an older one may be gone:

| version | what it is | memory | kept |
|---|---|---|---|
| `local/juicebox:3` (what `juicebox` gets, since 2026-12-10) | `:2` plus `tools/harness/setup.sh` at main (d68bfa1: #91-#94; geod, avconferenced and cryptexd fixed, crash reports off) and one completed first boot with a clean Visor build (578 s); `tools/processes`' sources put in tester's home by hand (setup.sh had run the image's older copy line: #96) | 16 GB is enough | yes |
| `local/juicebox:2` (by its full name) | `:1` plus `tools/harness/setup.sh` at main (#81) and one completed first boot with a clean Visor build: the system's first-run work (icon caches and the like) is done | 16 GB is enough | yes |
| `local/juicebox:1` (by its full name) | juicebox v0.1.0, never booted | **24 GB** (`memory_gb: 24`) if its first boot builds anything | may be pruned |

A never-booted image does its first-run work in its first boot, and with a build at the same time the GPU host's
shared memory (x86Sim's mtlvk) grows past 5 GB: a 16 GB lease ran out of memory and stopped answering. With the
first boot done, it levels off at about 2.5 GB. (Why it grew: iokitd never gave back what a process had made at
the GPU's host once the process was gone, and a first boot has thousands of short-lived processes that draw. Fixed:
a process's GPU client now deletes its objects at the host, and its shared memory, when it goes.) So a lease of `:1`
(or of any image saved before its first boot)
gets 24 GB, or its first boot is left to finish before a build starts. The next image to be saved should get its
first boot first, as `:2` and `:3` did.

**The image is private and is not to be redistributed.** It contains Apple's software. It stays in Nimbus' own
store (or a private registry) and never goes to a public registry, a public asset, or anywhere outside. This
repository holds none of Apple's files and stays that way; a container built from it by the steps below gets them
from Apple's CDN and from a Nimbus macOS VM, inside the lease.

## From this branch to a simulator's screenshot

Run from first to last on a fresh Nimbus container lease on 2026-12-01. Nothing of Apple's leaves the lease: the restore image comes from Apple's CDN, Xcode and
the simulator runtime from a Nimbus macOS VM.

**1. The lease.** A container of the `ios` image (`ghcr.io/attilathefun/agent-sim-arm64`, the pinned digest), 8
CPUs, 16 GB of memory and a disk of exactly 120 GB (Nimbus keeps a template for each image and disk size: until its
fix ships, no other size). The disk ends about 95 GB full. Run everything as root.

**2. Darling and the root** (about 12 minutes, most of it Apple's download):

```sh
git clone https://github.com/AttilaTheFun/juicebox /root/juicebox && cd /root/juicebox
bash rebuild.sh /root/macos2          # progress in ~/rebuild.log; the root is /root/macos2/root
rm -rf /root/macos2/fs /root/macos2/cache   # what the root was made from: 22 GB
python3 make-user.py /root/macos2/root tester tester --admin --autologin --sudo-nopasswd
```

After a change here, `bash install.sh` rebuilds what changed (a minute); `build-applehost.sh` alone
is enough for `applehost.c`.

**3. Boot.** `bash boot.sh /root/macos2/root /sbin/launchd <seconds>` boots Apple's launchd as process 1 and
ends the container when the seconds are up. One boot at a time. What you want run goes in
`<root>/private/var/db/agent-sim-run.sh` (run once, as root, by a LaunchDaemon; its output is `/tmp/agent-sim-run.out`
in the lease, and a path below `/Volumes/SystemRoot` in the container is the lease's own). The desktop is up some
40 s in; give a script a `sleep 15` first. Without launchd, `bash run-init.sh <root> <script> [seconds]` runs
a script as the first process (its own prefix: `DPREFIX=/root/.macos-prefix-cli`; stdin is not a terminal, so give
programs that read it `< /dev/null`). The prefix (`~/.macos-prefix`) is the root's writable layer: delete it for a
clean system.

**4. Xcode's tools.** Copy Xcode into the root from a Nimbus macOS VM (`xcode_27_2`), as tar streams over a socket
(a VM reaches a container only through a forwarded port: lease the container with `ports: [9099]`, listen there,
and have the VM send to its gateway, `192.168.64.1`, at the port the lease prints):

```sh
# in the VM, from /
sudo COPYFILE_DISABLE=1 tar -cf - --exclude Library/Developer/CoreSimulator/Volumes \
  --exclude Library/Developer/CoreSimulator/Images --exclude Library/Developer/DeveloperDiskImages \
  Applications/Xcode.app Library/Developer | nc 192.168.64.1 <port>
sudo COPYFILE_DISABLE=1 tar -cf - Library/Apple | nc 192.168.64.1 <port>
```

Each stream is unpacked with `tar -x` (GNU tar says it ignores Apple's extended headers, thousands of times:
harmless), into the root once `rebuild.sh` has made it, or into a directory beside it that is then linked in
(`cp -al <stage>/. <root>/`; the few files the root already has stay the root's). Then, in the container: `xcodebuild -license accept`
(it writes `/Library/Preferences/com.apple.dt.Xcode.plist` into the prefix, so again after the prefix is deleted)
and, for runs without launchd, `mkdir -p /var/folders/zz/zyxvpxvq6csfxvn_n0000000000000/{C,T,0}`. With
`DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`: actool, ibtool for AppKit, momc, clang, swiftc,
codesign and xcrun work under `run-init.sh`; ibtool for iOS needs step 5 and launchd.

Xcode's Metal compiler (Apple Cross, 2026-12-07; Xcode 27.2): it is not in Xcode.app but a MobileAsset
(`xcodebuild -downloadComponent MetalToolchain` on the Mac), mounted there as a cryptex at
`/private/var/run/com.apple.security.cryptexd/mnt/com.apple.MobileAsset.MetalToolchain-<version>/Metal.xctoolchain`.
Copy that mount into the root (say `/Library/Developer/Toolchains/Metal.xctoolchain`) and call `usr/bin/metal` and
`usr/bin/metallib` by path (`xcrun metal` says "missing Metal Toolchain": it looks the asset up). They run under
`run-init.sh`, with no GPU and no daemon, in about 110 ms and 47 ms, and with `SDKROOT` set their output is a Mac's
byte for byte: a `.metallib` always; an `.air` when the three paths it records are spelled as on the Mac (the
source's, the sysroot's: the versioned SDK name xcrun resolves, and with debug information the compiler's own).
For the last, make the Mac's path at the top of the job, since `/var/run` is emptied at every start of a container:
`mkdir -p` the cryptex directory and `cp -al` the toolchain into it (a symbolic link is not enough: the compiler
records its resolved path), then call `metal` through that path.

**5. The simulator.** In the VM, `xcrun simctl list runtimes` mounts the runtime; copy it from the cryptex mount
(the mount below `CoreSimulator/Volumes` comes and goes), 17.5 GB, about 3 minutes:

```sh
# in the VM
cd /private/var/run/com.apple.security.cryptexd/mnt/com.apple.iPhoneOS.SimulatorRuntime-*/Library/Developer/CoreSimulator/Profiles/Runtimes
sudo COPYFILE_DISABLE=1 tar -cf - "iOS 27.2.simruntime" | nc 192.168.64.1 <port>
# in the lease: unpacked into <root>/Library/Developer/CoreSimulator/Profiles/Runtimes, then, once
python3 bake-sim-cache.py "<root>/Library/Developer/CoreSimulator/Profiles/Runtimes/iOS 27.2.simruntime/Contents/Resources/RuntimeRoot/System/Library/Caches/com.apple.dyld/"dyld_sim_shared_cache_arm64*
```

(`bake-sim-cache.py` changes the cache's files, each once, and leaves the others as they are.) Then in the run
script, as the logged-in user:

```sh
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 15; $DEVELOPER_DIR/usr/bin/xcodebuild -license accept
U="/bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /usr/bin/env DEVELOPER_DIR=$DEVELOPER_DIR"
$U $DEVELOPER_DIR/usr/bin/simctl boot "iPhone 17"
sleep 170                                   # the home screen, on 8 cores without a GPU
$U $DEVELOPER_DIR/usr/bin/simctl launch booted com.apple.mobilesafari
sleep 25
$U $DEVELOPER_DIR/usr/bin/simctl io booted screenshot /Volumes/SystemRoot/tmp/safari.png
```

with a boot of 300 seconds or more, 400 for a device's first boot (it shows its progress bar for some minutes;
later boots reach the home screen in about three). `simctl boot` answers in about 20 s.

**Building** (2026-12-02). Bazel 9.3.1 (its Java server, its sandbox and process-wrapper) builds Visor's iPhone app
in the container with rules_applecross's toolchain and Xcode's SDKs, actool and ibtool: the same 24 files as a Mac's
build, 19 of them byte for byte, the executable but for the 31 bytes that differ between two Mac builds too. With
the GPU's commands run by Metal itself on the same Mac (`metalhost/`: `relay.py` in the container, `metalhost` on a
Mac, which dials it), the app icons actool renders and Assets.car (all 22 renditions) are the Mac's byte for byte,
and rules_applecross's `tools/xcode_equivalence.py` lists between a Mac's build and the container's what it lists
between two Mac builds: the signature and the executable. On mtlvk with no GPU (Mesa's lavapipe, no Mac anywhere)
the icons are the Mac's to within 2 levels of 255 in 99.8% of their pixels (3 at most; 85% of them equal), 16 of
Assets.car's 22 renditions are the Mac's byte for byte, and the tool says the same with `--approximate-icon-rasters`.
Compiles run side by side (a clean build of Visor, 677 actions on 8 cores, takes about four minutes); the machine ID
`boot.sh` makes is what lets clang lock the module cache. Names resolve (getaddrinfo, curl, git and Bazel's
downloader over HTTPS): `boot.sh` says the container's interface, router and name servers to configd, and applehost
answers NECP (the kernel's side of Network.framework's paths, which mDNSResponder asks its servers over) with one
path over that interface; IPv4 only, and none of the kernel's flows or policies. A build needs no desktop: without `--autologin` (no `/private/etc/kcpassword`) the system is some 180 processes and
3.5 GB instead of 390 and 7 GB, actool renders the same bytes, and the whole build, every dependency fetched by name
into empty caches, takes about eight minutes (run it with `sudo -u <user> -H`). Not there: bazelisk, which downloads
Bazel and then waits for ever on its socket (Go's network poller on this kqueue); put Bazel's own binary at
`/usr/local/bin/bazel`. codesign signs there as on a Mac, ad hoc and with an identity imported into a file
keychain (`security create-keychain`, `unlock-keychain`, `import`, `set-key-partition-list`): the same app and
certificate give the same CDHash on both, and an ad hoc signature the same bytes. An Apple Development identity with
a provisioning profile signs too (2026-12-03: Visor's app, its widget and entitlements; `codesign --verify --deep
--strict` passes with the chain up to Apple Root CA), given what a fresh Mac also wants: a p12 with a password
(Apple's `security import` refuses an empty one), a default keychain before `security cms -D` reads the profile, and
Apple's WWDR intermediate in the System keychain (`security add-certificates -k /Library/Keychains/System.keychain`;
in the file keychain alone the identity is called valid and codesign still finds no chain). A secret kept in the
lease's `/dev/shm` is not seen inside (the system's `/dev` is its own): mount a tmpfs elsewhere, seen under
`/Volumes/SystemRoot`. Networking as tools use it (2026-12-03, in a booted system as the user): curl, `git` over HTTPS and SSH, Python and
pip, URLSession (`nscurl`; Network.framework registers a flow with NECP before it opens a socket), `swift package
resolve`, and Go programs: bazelisk downloads and runs Bazel, `gh` reaches the API. Go hung one run in four until
a program's `sigaltstack` outlived the call that set it (see applehost.c, at the end of `sigsys`); `boot.sh` marks
global IPv6 unreachable where the lease's leads nowhere. Not there: `ping` sends and hears nothing (Linux's ICMP
datagram sockets give no IP header and their own identifier). Xcode alone is enough (no simulator
runtime).

**Metal itself as the GPU's host** (2026-12-02; `metalhost/`). mtlvk draws on Vulkan; for what a Mac draws, bit for
bit, iokitd's commands go to a Mac's Metal instead:

1. In the container, before the boot: `python3 -u metalhost/relay.py /tmp/macos-mtlvk.sock <port>` (a port of
   the container that a Mac can reach: a Nimbus lease's forwarded one). It keeps the buffers' memory, which no Mac
   across a network can map, in step both ways. Start one afresh for each boot.
2. On a Mac (a Nimbus macOS VM): `swiftc -O -o metalhost metalhost/main.swift`, then
   `metalhost --connect <container's address>:<port>` in a loop (it ends when a boot does; from a Nimbus VM the
   container's forwarded port is at 192.168.64.1).
3. Boot with `METAL_HOST_READY=1` (`boot.sh` then leaves the socket to the relay and starts no mtlvk). One program of
   the container is one "program number" at the host: a command buffer's ID >> 40.

For looking at what is drawn, all at the host and by its environment: `METALHOST_STORIES=1` (every command buffer in
short: its pass, pipelines by their functions' names, bindings, draws), `METALHOST_DUMP=<dir>` (the textures each one
drew, raw, level 0, rows packed: `<ordinal>-<texture>-<W>x<H>-f<format>.raw`; `METALHOST_DUMP_READS=1` for those it
read too), `METALHOST_HEX=<command buffer>` (bound buffers' bytes and what the shaders read, at each draw),
`METALHOST_CHECK=1` (a draw whose shaders read what is not bound), and `METALHOST_RECORD=<file>` with
`metalhost --replay <file>`: a run again in seconds without the container, `METALHOST_ONLY=<program>` for one
program's command buffers (always: the desktop's own passes over its wallpaper's two-plane surface hang the GPU, and
enough of them took a VM's GPU away until it was restarted), `METALHOST_LIMIT=<n>` to stop the `METALHOST_HEX`
command buffer after n draws; a replay ends at that command buffer and keeps its working attachments. `METALHOST_PATCH=<file>`
changes a bound buffer's bytes before a draw (lines of `<command buffer> <draw> <slot> <offset> <hex bytes>`), for
trying a recorded pipeline with inputs of one's choosing. A record holds
Apple's shaders: it stays in the lease it was made in.

**mtlvk on lavapipe against Metal, pass by pass** (2026-12-03). `metalhost/replay.py` plays one recorded run
(`RELAY_RECORD=<file>` on the relay) into either host and reads every pass back through the protocol; `compare` says
where two hosts' dumps differ. For Visor's icon (119 passes) no pass is equal and none is far off: the first passes
differ in 0.002 to 0.3% of their values by one unit in the last place of a half, a jump flood turns that into other
seeds winning ties, and the final composite differs by a few such units in 43% of its pixels (the "within 2 levels
of 255" of the finished icon). The first passes' difference is all on path edges of inexact slope, and its cause is
measured: an Apple GPU divides `float`s under fast math as `x` times its own reciprocal of `y`, and that reciprocal
is an approximation (of all 2^23 mantissas, one unit above the correctly rounded value in 859,417 and one below in
8,757; the same at every exponent and sign; no estimate-and-Newton form fits it). metal2vulkan emits one correctly
rounded division there. Measured the same way since (by the Apple Cross session, 2026-12-03): on `half`, exp2, exp,
rsqrt, sqrt, log2 and 1/x are correctly rounded (one or two inputs of 65,536 aside) and a/b is the half of the
`float` division; on `float`, exp(x) is exp2(x * 1.44269504f), exp2 is 2^floor(x) times a table of the fraction's
2^23 values (one unit above the rounded value in 36% of them, never below), sqrt(x) is x * rsqrt(x) rounded once,
and rsqrt is correctly rounded in 95.6% (one unit off otherwise). Matching the division takes that reciprocal as a
table measured on a Mac; nothing here does yet, and
the later passes' differences (blending and dither arithmetic on halves) are not looked at.

**Known faults** (2026-12-01). HEIF pictures decode (`sips` on a `.heic`, in a booted system: the decoder is an XPC service) but for a
band at the bottom of a large one. In the simulator: the wallpaper is black (home-screen icons and the Maps widget draw since 2026-12-04: an IOSurface's
memory reaches the simulator's processes as the surface's own pages, not a snapshot of them; glass, blurs and the
Calendar widget draw). No input (touches, keys),
no app install tried, no audio, tvOS and watchOS not tried. On the Mac side: see the state below (the default
wallpaper, Dock icons, shadows). FSEvents streams register and deliver nothing. `sudo` works; real passwords at a
login window do not (the user is logged in automatically). Files are reported as owned by the caller (its effective
ID; #71), not by their real owner, so whatever checks owners strictly complains: `sudo` with a password (its
timestamp directory is "the user's"), some installers, codesign's checks, ssh's key-permission checks. tester's
passwordless `sudo` avoids it.

State (2026-12-01, macOS 27.0.1 26A434, in one Nimbus container lease):

- A logged-in desktop (2026-12-01): with a user made by `make-user.py --autologin`, loginwindow, authd and
  SecurityAgent log the user in, launchd makes the user's domain, and Finder, the Dock, SystemUIServer,
  WindowManager, ControlCenter and some seventy agents start and stay up. WindowServer composes the frame through
  Apple's Metal plugin, iokitd and mtlvk: the menu bar (the Apple menu, Finder's menus, Spotlight), Finder's
  desktop icon with its label, the Dock's bar with the Trash, and the system's alert windows with their text and
  icons. Synthetic events work (`tools/click.js`, after `tools/grant-events.sh`): a posted click presses an
  alert's button. App Sandbox programs start (secinitd answers them; the wallpaper's and the widgets' extensions
  run).
- The wallpaper draws, as a still picture or the default's video. Not there: the
  Dock's app icons, compute passes (blur, glass), window shadows (drawn as opaque black), some stray triangles,
  real input devices. Two alerts come up at login (an unreadable disk, a missing keychain). `boot.sh` ends the
  prefix's darlingserver when its time is up: start one boot at a time (a boot started while an earlier `boot.sh`
  still waits is ended by it; that was most of what looked like boots dying early).
- Xcode's command-line tools work (2026-12-01, Xcode 27.2 copied into the root from a Mac: `/Applications/Xcode.app`,
  `/Library/Developer`, `/Library/Apple`): actool (colours, images, app icons), ibtool (AppKit under `run-init.sh`;
  iOS under launchd with the simulator runtime), momc, clang, swiftc, the linker, codesign, lipo, xcrun and
  xcodebuild; programs built there run there. Against Xcode on a Mac, 215 of rules_applecross' 223 ibtool cases
  come out byte for byte the same (the other 8 need the tvOS and watchOS runtimes), and an asset catalog differs in
  one byte (the image encoder says "software"). Two set-up steps: `xcodebuild -license accept` (it writes into the
  prefix), and without launchd `mkdir -p /var/folders/zz/zyxvpxvq6csfxvn_n0000000000000/{C,T,0}`.
- Apple's iOS simulator boots and draws (2026-12-01): with "iOS 27.2.simruntime" copied to
  `/Library/Developer/CoreSimulator/Profiles/Runtimes` and its cache rewritten once (`bake-sim-cache.py`: the cache
  reads a thread register only a kernel can set), `simctl boot` brings a device to Booted, some 200 of its processes
  stay up (launchd_sim, backboardd, SpringBoard, widgets), and `simctl io booted screenshot` shows the home screen
  about three minutes later: status bar, widgets, icon labels, the Dock. Run it as the logged-in user, as on a Mac
  (`launchctl asuser 501 sudo -u <user> -H env DEVELOPER_DIR=... simctl ...`): as root, the device's shutdown takes
  the system with it. Not right yet: the wallpaper is black, app icons are placeholders, widgets are empty. Not tried:
  launching and installing apps, input.
- Compute passes run at the host (2026-12-01): a compute pipeline, its textures, samplers and buffers and its
  dispatches go to mtlvk as render passes do. Kernels with an imageblock (CoreAnimation's blurs, CoreImage's) need
  mtlvk to be told the imageblock's size (`mtlvk/` has it; an x86Sim mtlvk without it needs
  `IOKITD_NO_IMAGEBLOCK_KERNELS` set for iokitd, or the first blur stops mtlvk).
- File watches work (kqueue's vnode events; no file was ever watched on arm64 before: see `install.sh` and
  `patch-kernel.py`), and FSEvents streams register (fseventsd starts; it delivers no events yet).
- `sample <process>` works on a hung program (addresses only; `ipsw dyld a2s` on the root's own cache names them),
  and a fault in the trace names the file and offset of code that is in no cache.
- The root goes without syspolicyd and biometrickitd (see `make-root.sh` for why).

- The clock is Apple silicon's (2026-12-01): mach time in 24 MHz ticks, timebase 125/3, wherever it crosses to
  Apple's programs. Swift's runtime and others convert with that factor without asking; with nanoseconds every
  Swift sleep and timeout ended at once. `tools/clocks.js`, `timers.js`, `dtime.js` and `dafter.js` check clocks,
  waits and libdispatch's timers from inside the system (`osascript -l JavaScript`, which also runs without launchd).
- Programs built for plain arm64 run as well as Apple's arm64e ones (a Swift program built by Xcode does), on the
  same cache with the same dyld, as on a Mac.
- Command-line programs run: Apple's bash, zsh, perl, awk, ls, ps, sysctl, plutil, sqlite3, curl, ssh, sw_vers and
  the like, with threads, pipes, fork, exec and posix_spawn. Fifty launches of `/usr/bin/true` take 0.52 s; an idle
  process is 14 MB (PSS), 1.7 MB of it private.
- Apple's launchd runs as process 1 and starts the system's daemons: about 350 programs in a 70 s boot, some 78
  processes running. They answer each other: from a script that launchd starts, `launchctl print system` and
  `launchctl list` (405 services), `ps`, `id` (opendirectoryd), `defaults read` (cfprefsd), `dscl . -list /Users`
  and `log show` (logd's unified log) all work. configd, notifyd, securityd, loginwindow and the like stay up. Two
  faults are left per boot: an assertion in analyticsd and a trap in Spotlight's metadata server.
- Darling's own programs run beside Apple's (started with `DYLD_ROOT_PATH` naming Darling's tree; mldr loads them
  above 2^46). Darling's `iokitd` runs this way as a LaunchDaemon and is the host's IOKit; `iokitd` adds the
  services Apple's programs look for first (IOHIDSystem with its shared event memory, and stand-ins by name for the
  TimeSync driver). With `IOKITD_TRACE` it says what it is asked: `/tmp/iokitd.err` is the list of what is missing.
- WindowServer starts, opens IOHIDSystem, gets its time-sync manager from clocksyncd, makes its session and finds
  the display: `iokitd` publishes a virtual Mac's (`AppleParavirtDisplay`, an IOMobileFramebuffer, 1920 by
  1200) with IOSurfaceRoot beside it. WindowServer looks up the display's surface, which applehost maps into it,
  and submits a first swap; iokitd writes each submitted frame to `/tmp/iomfb-frame-<n>.ppm` (black so far). It
  registers its hot-plug, power and vsync callbacks (notification ports; none is called yet).
- WindowServer runs with Apple's own Metal plugin for a virtual Mac's GPU (`AppleParavirtGPUMetalIOGPUFamily`,
  unmodified), and what it draws is drawn: `iokitd` answers the GPU's kernel interface as a virtual Mac's
  kernel does (device, queues, resources, shared memory, submits; learnt with `metal-probe` on a real one),
  reads the plugin's command stream and hands it to **mtlvk**, x86Sim's Metal on Vulkan (Mesa's lavapipe without a
  GPU; `boot.sh` starts one), which the iOS phones draw with too (`iokitd/MetalHost.h`): shader functions
  as the metallibs they arrive as, render pipelines from Metal's own packed descriptions, samplers, depth and
  stencil states, textures over the program's memory, over IOSurfaces, or the host's own, and the dozen commands
  WindowServer uses (render pass, pipeline, buffers, textures, samplers, viewport, scissor, draws). The probe's
  triangle reads back right, and WindowServer's first frame is its startup gray, then black. applehost maps what a
  kernel would map into the caller and carries the connection's traps.
- WindowServer finishes starting and serves; the display says it is plugged in and WindowServer sets it up
  (gamma, a swap). loginwindow makes its session and runs its event loop (with `/private/var/db/.AppleSetupDone`
  in the root; without it, it starts Language Chooser, which waits for Bluetooth), but shows nothing yet: it is a
  first boot with no user, and it waits on the installer's and Setup Assistant's services. No vsync is sent yet,
  and each submitted frame's surface is not yet what the display shows (`MTLVK_DUMP_PASSES` writes every pass).
  macOS 27's WindowServer has no software compositor: without an accelerator (`IOKITD_NO_ACCELERATOR`) it waits
  30 s and aborts.
- Programs are who their signatures say: entitlements, signing identifier, team, state and code hash come from the
  code signature in the program's file (`csops`), every program is in the trust cache and meets launch constraints
  (AMFI), and audit sessions exist (a session per login, in each message's sender token). Servers that vet their
  callers (WindowServer, launchservicesd, containermanagerd and with it airportd, apsd, cloudd) work for it.
- The system stays up: a minute in, about 100 processes run and launchd has restarted nothing critical. (Before,
  launchd began a reboot some 25 s in, "critical process crashes: runningboardd": the root has to look like an
  APFS volume on a disk that IOKit and DiskArbitration know, with Preboot a volume of its own.)
- Still failing each boot: Spotlight's `mds` (a fault), `analyticsd` (an assertion), a few daemons that restart
  (KernelEventAgent, xprotectd, containermanagerd_system, lsd), and some that stop on a trap again and again
  (mobileactivationd, callservicesd, ThumbnailsAgent, identityservicesd, CommCenter). `log show` works from
  a script inside the system (private data is redacted); it is the best view of what a program thinks is wrong.

Seeing what happens: `APPLEHOST_VERBOSE=1` in a process's environment traces it and what it starts (system calls with
paths, what is written, kevents, sysctl names, faults with a backtrace, abort reasons). A file
`<root>/private/var/db/applehost-verbose` asks for a short trace of every process (launchd's children get a clean
environment) in `/tmp/applehost-trace.log`. Three more files there are for hunting one thing down: `applehost-probe`
(addresses of the program whose registers to show when reached), `applehost-watch` (a string to follow in memory)
and `applehost-find` (a string to look for when a program aborts). `ipsw dyld a2s <cache> <address>` names an address of the cache.
A first line in `applehost-verbose` (part of a command line, such as `libexec/opendirectoryd`) gives the processes
it matches the full trace in that file; every line names its process. `applehost-backtrace` holds a call's number
(a Mach trap's negative, and how many times) whose callers to show, or `dump <seconds>` for where every waiting thread is by then.
Results of Mach traps are in hexadecimal. launchd's own log is in the prefix,
`private/var/log/com.apple.xpc.launchd/launchd.log` (why it restarts or shuts down); `diskarbitrationd -d` writes
`private/var/log/diskarbitrationd.log`; `/tmp/iokitd.err` is what IOKit was asked and did not have.

Known gaps: a thread
Apple's libpthread made runs its system calls on its own stack; launchd's log socket fills up (its reader is not
woken); `xcrun`-style tools need Xcode in the root; the mount phases of boot are a stand-in (`make-root.sh`).
