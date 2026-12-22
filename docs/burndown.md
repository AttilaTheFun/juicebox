# Burn-down: where juicebox still differs from a macOS VM

Every known difference between juicebox (Apple's userland on Darling in a Nimbus container) and a Nimbus macOS VM
(`xcode_27_2`: macOS 27.0.1, Xcode 27.2, the iOS 27.2 simulator): wrong results, bugs, and work that is slower.
Each item says how it was measured, where it stands and what comes next. It's updated as items move. The plan for
moving CI jobs over is in [ci-burn-down.md](ci-burn-down.md), and rules_applejuice's own list (builds against
rules_apple on a Mac) is in that repository's `docs/burndown.md`.

Last updated 2026-12-21 (S1 on ci:10 by lease; S16; P5). The CI image at that point was `local/ci:10` (juicebox 6c7e204, with #161, #162 and #163).

## Status at a glance

| | open | worked around | closed (recently) |
|---|---|---|---|
| Rendering (GPU) | R1, R2, R3, R5, R6 | | blending into RGBA16Float from float outputs (#163); vertex interpolation's tile model (#162); the half → unorm8 store (metal2vulkan#4); rcp/rsqrt (#154); the distance filter's sum order (metal2vulkan#3) |
| Simulator and system | S1 (Visor's flake), S2, S3, S7, S11, S12 | S4, S5, S6 | `clonefile` of directories and `ru_maxrss` in bytes (S10, S13; this change); XCUITest's launches and Swift Testing's exit tests: processes spawned to start suspended (S1's Counter test, S9; this change); `nimbus.internal` in the Mac (#161); GitHub's step files from the Mac (#164) |
| By design (stays on a VM) | D1–D4 | | |
| Performance | P1, P2, P3 | | boot (4–7 s, faster than a VM) |

## Rendering (GPU): Metal through mtlvk, metal2vulkan and lavapipe

The bar is Visor's app icon rendered by Xcode's own actool, bit for bit as on a Mac VM. The model of each
operation is measured black-box and recorded in `tools/gpu-precision/FINDINGS.md`.

| # | What differs | Measured | Status, next |
|---|---|---|---|
| R1 | **Visor's icon** (rules_applecross's `icon_flattened.py` set) | 9,137 differing pixels in total (2026-12-20, a ci:9 lease with main's lavapipe). iOS: 120 px 36, iPad 152 px 40, 1024 any 1,823, dark 2,502, tinted 262. macOS: 1024@1x 1,767, 512@2x 1,675, 256@2x 508, 128@2x 206, 64@2x 100, 32@2x 42, 16@2x 9. `.icns`: 0, 43, 4, 120. Almost every channel is off by 1; the largest difference is 8 levels (macOS 128@2x). It was 10,000 before #162 and 13,176 on 2026-12-18 | Open: R2 and R5 are what's left in it |
| R2 | **The icon's first pass**: an exterior path draw's antialiased coverage | Whole-pass replay (`replaypass.swift`) against the Mac's capture. Attachment 1 (RG32Float coverage) differs from draw 6 (`path_exterior_fragment`) at path edges, by 26–426 ulps. The colour first differs at draw 10, the accumulator that reads it. The distance filter then carries it: 14 px in that pass, 4 in p11, 62k by p16. 73 of the icon's 122 passes are identical. Every draw replayed alone with the Mac's inputs (the distance filter's and this pass's) is exact in colour attachment 0, except R5's, whose replay isn't faithful yet | Open. Next: derivatives (`fwidth`) and the edge-distance arithmetic, and test the interpolation model's share (`JUICEBOX_APPLE_INTERP` didn't reach lavapipe through `juicebox-ci run -e`) |
| R3 | **Vertex-output interpolation** (lavapipe's tile model, #162) | varying.swift's 16 cases: 89.5% of u and 94.5% of v values bit-exact (13.0% and 23.7% before). Power-of-two cases, g500 and g300o are exact. For about one triangle in ten, the Mac's 1/area is one 25-bit unit off a correctly rounded one, which the model can't reproduce | Open, near its limit. Perspective (w ≠ 1) wasn't measured and keeps llvmpipe's plane |
| R4 | **float32 rcp and rsqrt** | The fitted model gives the Mac's value for 99.71% (rcp) and 99.83–99.84% (rsqrt) of floats; the rest are within 1 ulp | Accepted for now: the rest is the Mac's fixed-point noise |
| R5 | **The icon's R8 mask pass** (cb0002-p03) | 2,101 differing pixels (2,863 before #162). The replay of its draw doesn't reproduce even the Mac's own capture (25–30% of bytes differ): it samples a BGRA8 texture with unnormalized coordinates and a channel swizzle | Open. The replay tool comes first, then the draw |
| R6 | **Source-over blending into R32Float** | blend32.swift: the RG32Float and RGBA32Float form `fma(d, 1−α, RN32(s·α))` gives 65,522 of 65,536 values; R32Float follows something else (best guess `d + (s − d)·α`, 54,581) | Open, low priority: nothing measured uses it |
| R7 | **A float stored into 8-bit unorm, at ties** | 127 of 65,536 values (2026-12-19): lavapipe multiplies in float32, the Mac exactly | To re-measure |

## Simulator and system

| # | What | Measured | Status, next |
|---|---|---|---|
| S1 | **XCUITest on the iOS 27.2 simulator.** (a) Visor's probe: the app launched, then every "Requesting snapshot of accessibility hierarchy" failed, ending with `kAXErrorServerNotFound`. (b) juicebox's own Counter UI test (`tools/uitest`), which passed on 2026-12-05, hung on one ci:10 lease at "Launching app with identifier: dev.juicebox.CounterUITests.xctrunner" (`wait_for_debugger = 1`) | (b): CoreSimulator launches the runner and the app spawned to start suspended and lets them go. Since #52, applehost stopped such a process itself, which left no task hold for `task_resume` to release (`KERN_FAILURE`). Now darlingserver stops it and releases it on `task_resume` or a SIGCONT, as XNU does (#169). On ci:10 it varies by lease: a fresh lease passed the Counter test 8 of 8 (5 cold, 3 warm), another 3 of 8 (four "failed to launch", one hang to 600 s; 2026-12-21). Likely: a launch hangs or fails when its release comes before applehost's own stop, which Swift Testing's exit tests always hit (S9). On ci:11 (#169, #170): 23 of 24 (20 of 20 in a loop of 5 cold and 15 warm). The one failure lost testmanagerd at the first screenshot after reading the app. Warm runs slow down over a simulator's life (25 s → 46 s over 15 runs) | (b) closed. (a): Visor's `testFixtureSlashCommands` passes; `testFixtureScreens` passed 3 of 6 (failures at the 12th relaunch, a UI query timing out at the 8th screen, a hang), with darlingserver ≤ 0.33 GB. Next: what grows over a simulator's life (processes, descriptors, ports, memory, load). Visor's iPhone site shots stay on the macOS VM until it's understood |
| S2 | **`xcrun simctl spawn` and `simctl getenv` crash** (SIGSEGV) | `simctl spawn <booted> /bin/echo hi`: EXC_BAD_ACCESS at address 0x24, in shared-cache code on a simctl worker thread. No crash report is written | Open. Symbolicate under lldb (it works in the Mac); a suspect is S3 |
| S3 | **`posix_spawn: port action 2 not supported`** | Darling logs it at every boot and around many spawns | Open: what each caller loses isn't known yet |
| S4 | **The simulator's screen stays black for ~90 s after `bootstatus`** | 2026-12-14 ([ci-burn-down.md](ci-burn-down.md)) | Worked around: wait for a lit screen. agent_ui's proof notes about 85 s for an iPad app to draw |
| S5 | **launchd or SpringBoard ends after the lease's Linux PIDs wrap** | 1–2 UI runs in 6 on a long-lived lease ([ui-flake.md](ui-flake.md)) | Worked around: CI leases are fresh, and `boot-run.sh` warns |
| S6 | **Name lookups inside the Mac** | The Mac reads its own `/etc/hosts` plus the container's (#158, loopback names since #161); everything else goes through the egress proxy | Worked around: Bazel's cache reaches `nimbus.internal` (0 "nodename" on ci:10) |
| S7 | **Bazel cache uploads from the Mac time out now and then** | visor 50697686238: one 3-blob batch timed out after 60 s to `nimbus.internal/127.0.0.1:7490` through egress-forward; the build passed | Open, on Nimbus' side if it repeats: send the times |
| S8 | Harmless warnings | `malloc: xzm: failed to initialize deferred reclamation buffer`, `fsctl: unsupported request 0xC004682F` (xcodebuild), `sys_proc_info(): Unsupported pidinfo flavor: 9` | No effect seen; listed so they aren't mistaken for causes |
| S14 | **`AppIntentsLiveEntityService` crash loop** (seen once) | One "crashed 3 times within a minute" in the first smoke run on a ci:11 lease (2026-12-21); none in 28 Counter runs since (20 on ci:11, 8 on ci:10), nor in earlier runs on ci:10 | Watch: if it comes back, its crash reports and what started it |
| S15 | **The simulator slows down over its life**: UI tests take longer and longer on one simulator, and long runs fail (Visor's `testFixtureScreens` 3 of 6) | 15 warm Counter UI test runs on one simulator (ci:11, 2026-12-21): test time 15.8 → 27.3 s; on ci:10 the same, with failing launches, iokitd's shared-memory files 4,412 → 17,466 in 6 runs and the container's shared memory 616 MB → 5.2 GB. Two leaks, both in long-lived processes. (a) **IOSurfaces**: iokitd never freed one. darling-iokitd#3 with applehost's port-socket lookup (#174) freed them, but was reverted: with it darlingserver crashed in about 9 of 500 restart-test runs (#175). Open again until that darlingserver bug is found. (b) **mtlvk**: 1.7 → 4.3 GB over those runs (most of the growth): iokitd's host buffers over surfaces' memory are deleted only when the GPU client goes away, which the render server's never does | Open. (a) next: a pid per IOSurfaceRoot connection, and whether the render server gets an app's death notice; first, whether restarting backboardd or the render server between runs drops the memory (a stopgap for long CI jobs, as a fresh boot every N tests). (b) with (a): delete a freed surface's host buffer in every GPU client, once the GPU's work on it is done |
| S16 | **"Host is down" launching a UI test's runner** (EHOSTDOWN: "Simulator device failed to launch com.apple.test.visor_probe-Runner") | Visor's `testFixtureScreens` on ci:11, 2026-12-21: the first run on a newly made simulator failed so after 3 screens, on a fresh lease; on a lease whose simulator runtime had had LaunchDaemons taken out and put back (P4), every run failed so, the simulator booted and given 90 s, its runner uninstalled, or it erased. Later runs on the fresh lease passed (11 of 12) | Open: the first launch on a new simulator; a lease whose runtime was edited is no evidence |
| S9 | **Swift Testing's exit tests hung** (`#expect(processExitsWith:)`) | Swift Testing spawns each child to start suspended and resumes it with `kill(pid, SIGCONT)` as soon as `posix_spawn` returns, which on XNU releases the suspension. Here the SIGCONT came before the child was stopped, and was lost; the children stayed in state T. With the fix (S1): a 3-test package passes in 3 s, against a hang to the 900 s limit before (2026-12-21) | Closed by this change |
| S10 | **`clonefile` answered ENOTSUP for a directory** | Nimbus' CI repository cache clones a directory per runner (nimbus#594); a file alone cloned already. Now the tree is copied, each entry with its owner, mode, times and extended attributes, symbolic links and FIFOs as they are, EEXIST onto an existing path (darling-xnu#4). `clonedir.c` on a lease, 2026-12-21: 12 of 12 checks | Closed by this change |
| S11 | **TCP half-close in Network.framework's client**: after an `NWConnection` sends with `isComplete: true`, it receives nothing more | Nimbus: `swift test --filter 'aConversationGoesBothWaysUntilTheClientEndsIt\|aClientThatEndsItsInputStillGetsTheWholeAnswer\|whatTheGuestSendsBeforeItClosesArrivesWhole'`. Probes (2026-12-21): BSD sockets through a kqueue relay, 3 MB after the client's `shutdown(SHUT_WR)`, 12 of 12 whole; Apple's `nc` 4 of 4; an `NWListener` server with a BSD client 5 of 5; an `NWConnection` client with a BSD or `NWListener` server, 0 of 5 (no bytes, no end) | Open. Next: what Network.framework's client waits on after its own end (kqueue's read filter or its own state), in a C probe of the same calls |
| S12 | **`chmod 000` doesn't stop reads** | Nimbus' tests: a file with mode 000 is still readable by its owner; reproduced with `gaps.c` (uid 501 opens it) | Open. Likely the Mac's processes running as Linux root, which permission bits don't stop (`CAP_DAC_OVERRIDE`); a prototype that drops it for non-root Mac users comes first, with its boot measured |
| S13 | **`getrusage`'s peak memory (`ru_maxrss`) was in kilobytes** | Nimbus' `theProcessSaysItsOpenFilesAndMemory` saw 23,680 (Linux's kilobytes) for a value in bytes. Now bytes, from `getrusage` and `wait4` (darling-xnu#3): 24,064,000 | Closed by this change |

## By design: what stays on a macOS VM

juicebox runs Apple's userland without Apple's kernel, so these checks would pass in juicebox without proving
anything. They stay on the two VM slots.

| # | What | Jobs |
|---|---|---|
| D1 | Gatekeeper and notarization verdicts (`spctl -a`, `stapler validate`), and AMFI killing an app at launch | nimbus and shireworks `sign-parity` |
| D2 | Mounting disk images (`hdiutil attach`) | `sign-parity` |
| D3 | Quarantine and syspolicyd as a Mac applies them to a downloaded update, with LaunchServices and the App Sandbox | shireworks' install check |
| D4 | Virtualization.framework and vmnet | nimbus' `network-check` |

Not yet tried, and maybe possible: launching a GUI app in the login session and picturing its window (nimbus' and
shireworks' proofs, which today take the VM lease's screenshot), and App Sandbox containers.

## Performance

| # | What | Measured | Status, next |
|---|---|---|---|
| P1 | **A clean Bazel build of Visor's iOS app** | 292 s, against 190–202 s on a Mac VM (1.45–1.54×). 1.66× the CPU, 2.25× of it in the system. Only 4.2 of 8 CPUs busy (2026-12-08, [build-time.md](build-time.md)) | Open: process start (P2) is most of it. The remote cache now reaches the Mac (S6), which matters more |
| P2 | **Process start** | `posix_spawn` + wait 6.0–7.5 ms against 0.60 ms (10–12×); a Mach round trip to darlingserver 57 µs against 0.2 µs (2026-12-08, [process-start.md](process-start.md)) | Open. Answering on the caller's processor ([per-processor-server.md](per-processor-server.md)) is parked |
| P3 | **Interpolating with the Mac's model** (#162) | Visor's icon rendered in 19 s against 17 s (one run each) | Watch |
| P4 | **What a simulator proof spends the processor on**, and a trim of its services that didn't work | agent_ui's proof (ded6b54) on a fresh ci:11 lease, 2026-12-21: 468 s. CPU during it: the simulator's diagnosticd 409 s, mtlvk 398, darlingserver 234, BackgroundShortcutRunner 70, Screen Time's extraction 37, widgets, News and Health 8–17 each. The simulator's diagnosticd also spun with nothing streaming once (16 s of CPU in 30 s idle) and not in a later check. **Tried and dropped: taking services out of the runtime** (their LaunchDaemons plists). All 15 out (diagnosticd, Health ×3, Intelligence ×2, Spotlight knowledge ×2, siriactionsd, linkd, News, Weather, Tips, media analysis, Screen Time): SpringBoard restarted 9 times (2 without), the proof past 18 min. 12 out (without Screen Time, siriactionsd, linkd): SpringBoard fine, but the simulator's launchd spent 561 s of CPU respawning jobs (22 s without) and the proof passed 17 min. At idle after boot no set differs; the respawning comes as apps launch. The services aren't independent: don't retry without one full proof per service | Open: the simulator's diagnosticd spin first (sample its stacks when it spins: a read that returns at once, a kevent that never clears); mtlvk and darlingserver are the cost of drawing |
| P5 | **The simulator's diagnosticd is busy**: 409 s of CPU in a 468 s proof (P4), 39–98 % of a core in 8 captures during UI tests | Its event loop (one thread: `epoll_pwait` with no timeout returning at once, `recvfrom` between) watches 215–255 descriptors, of which 0 or 1 was ready at each capture (a SEQPACKET socket with data, or an eventfd: plain input). Not a descriptor stuck ready: across the lease 20,884 SEQPACKET sockets, none with a closed peer (`pidfd_getfd` + `poll`), and a dispatch read source sees a peer's end, runs its cancel handler and closes the fd (probe `peereof.c`, SEQPACKET and STREAM). So a steady stream of real messages from a growing number of clients | Open: who sends them, and how much (log traffic is the guess, not shown); the fix is on the traffic, not the wakeup |

Measured at parity (for comparison): building and testing Swift packages (build_tools, server_kit, shireworks_kit,
whose installer tests with real ad-hoc-signed apps pass), agent_ui's tests and simulator pictures, `xcodebuild` for
the iOS Simulator, and a boot in 4–7 s.
