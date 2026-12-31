# Every CI job in Nimbus containers: the burn-down

Logan (2026-12-11): "ultimately i want *all* of my repos to run ci on juicebox containers for *every* job and only
need vms for agents to lease to test stuff".

End state:
- **macOS and iOS jobs:** every repo's jobs run in Nimbus containers. That means juicebox, Apple's userland on
  Darling, under the `juicebox` label.
- **Other platforms:** Linux, web, Windows and Android jobs run in Nimbus's Linux, Chromium, Wine and Waydroid
  images.
- **Mac VMs:** they stay only for agents' interactive leases.
- **Two jobs per repository** (Logan, 2026-12-30): one before a merge, one started by hand to prepare a release, each in
  one container that leases nothing. What the container can't do yet is fixed in juicebox or Nimbus, not worked around.

The starting point is Manager's inventory of 203 jobs in 20 repos (2026-12-11). Of those:
- 43 already run in Nimbus Linux containers;
- 12 run in containers that lease a Mac VM for a step;
- 2 use the old agent-sim labels;
- 147 run on GitHub.

## What still needs a real Mac (2026-12-30)

Read from each repository's main branch on that day. The order is burndown.md's ("What a Mac refuses and juicebox doesn't
yet").

| Repository | What still runs on a Mac | What it waits for |
|---|---|---|
| shireworks | The install check of a downloaded update | D3: quarantine, then the App Sandbox; and the process at the other end of a socket (`LOCAL_PEERPID`, `LOCAL_PEERTOKEN`) |
| nimbus | One test (`sandbox-exec` and sshd: Juicebox.swift's `vmOnly`); the network test | D3's sandbox; D4, which moves to the app's own first start after an update |
| three | The proof's pictures | Nothing here: it ran on `local/ci:32`, and its comparison is being moved to the Mac's own frames |
| p2prc | `release`'s proof: two simulators and Safari | Its clients talk to P2PRC's live nodes and TURN server, and a CI container has no network interface, only an HTTP proxy. It passes in juicebox on a lease, which has a network; not tried without one. Either the proof brings its own nodes and TURN on loopback, or the Mac gets the proxy as its system setting |
| isomer, shaker | `run: icons`, by hand when an icon changes | Leaves CI: the icon is drawn on a leased Mac and committed |

Moved over by 2026-12-24: overcast's proof (overcast#37, 27 pictures) and nimbus' (nimbus#656, 23), both 2026-12-24; swift_sql's `release` tests (its macOS half runs in juicebox alone now); open_router_cli's `test` (2026-12-24, on ci:16: all 130 tests), safari_migrator's `verify` (passed 2026-12-23, run 51342117118), github_drive's `verify` (2026-12-23: 15 of 15 tests, its pictures as v0.1.1's in every
pixel; `verify-release` has the same steps and hasn't run yet), images' `verify` (passed in juicebox 2026-12-23) and communication's `release` tests (its
workflow is on juicebox; no release has run it yet).

Forks (WasmKit, rules_swift and the like) run their upstream's workflows and aren't counted.

## How a job moves over

1. **Shadow.** The juicebox copy of the job runs beside the existing one and isn't required. It uses the same
   commit and the same inputs.
2. **Compare.** Each class below says what "the same" means for its jobs: exit status, test results, files
   byte for byte, verdicts, or pictures.
3. **Gate.** A job cuts over after 20 consecutive shadow runs, over at least a week, with no failure that only
   juicebox saw. Every difference gets a cause and a fix (in juicebox, Darling or the job), never a retry.
4. **Cut over.** The juicebox job becomes required and the old one is removed. The repo's Mac VM config is then
   kept only for agents.

The entry point is `tools/ci/juicebox-ci`. `up` boots macOS once per job. `run -- <step>` runs a step as
`tester`, in the job's checkout (macOS sees it under `/Volumes/SystemRoot`), with CI's, Nimbus's and the
proxy's variables passed in. It's a shell prototype that becomes a Swift executable once its shape settles.

### iOS simulator steps: wait for a lit screen, not only for `bootstatus`

`xcrun simctl bootstatus <device> -b` returns before the simulator's screen is drawn. On a `#ci-android`-sized
lease (8 CPUs, 16 GB) with Waydroid and macOS running beside it (2026-12-14, Nimbus 0.50.1's kernel):
- every screenshot stayed black (the same 71 KB frame) for about 90 s after `bootstatus` returned;
- the home screen (about 3.3 MB) appeared at 100 s;
- after that, an app drew fully about 15 s after `simctl launch`. Settings came to about 330 KB, close to a Mac
  VM's.

A proof or UI-test step that shoots or drives the device right after `bootstatus` gets a black screen or a
timeout. Wait until the screen is lit, as agent-sim's harness and the Mac primaries' fast boot did. For example:

```sh
juicebox-ci run -- bash -c '
  id=$1; xcrun simctl bootstatus "$id" -b > /dev/null
  for i in $(seq 1 60); do                      # up to 5 minutes
    xcrun simctl io "$id" screenshot /tmp/lit.png > /dev/null 2>&1
    [ "$(stat -f %z /tmp/lit.png)" -gt 150000 ] && exit 0   # the black frame is ~71 KB
    sleep 5
  done
  echo "the simulator screen never lit" >&2; exit 1' _ "$DEVICE"
```

The size test is a heuristic: a black frame compresses to almost nothing, and any drawn screen is far larger.
Boot the device once, early in the job, so this wait overlaps the job's builds.

The same lease ran all three platforms at once within its 16 GB: macOS up in 4 s, Android ready in 26 s,
`simctl list runtimes` in 43 s, and the iPhone's create, boot and screenshot in 123 s. Memory peaked at 11.2 GB used, leaving
4.9 GB available.

## The easy jobs, in order

1. **Plain macOS `swift test`:** build_tools, server_kit and swift_sql, plus the swift-test half of
   shireworks_kit. Each needs only a Darwin Swift toolchain and Foundation.
2. **Library Bazel tests that lease a whole VM today:** safari_migrator `verify` and images `verify`. images
   needs CryptoKit.
3. **The test half of nimbus and shireworks `verify`:** `mac_vm_tests.sh`. The picture half follows class C
   below.
4. **xctest bundles:** visor `test` first, then agent_ui `build-tests` and `test`, whose tests draw windows.
5. **iOS simulator proofs:** visor `proof-ios`, agent_ui `verify`, and overcast's iPhone and iPad half. These
   are also bound by class C's pictures.
6. **Apple builds that need no Darling at all:** these build with `--config=apple_on_linux` in a plain Linux
   container, as isomer, playground and p2prc do already:
   - visor `container-apple`, `populate-apple`, `build-apple` and `e2e-container-tool`;
   - agent_ui `build-tests`.

   Whatever won't build that way builds in juicebox instead. Visor's own container build already runs there:
   `bazel build` with Darwin's sandbox and Nimbus's remote cache.
7. **The iOS labels** `isomer-ios`, `playground-ios` and `nimbus-ios` (Visor's) run on image `nimbus-base`
   with Nimbus's mounted Apple files (`appleFiles`; 8 CPUs, 10 GB, 40 GB). Their steps call agent-sim's tools
   (`agent-sim phones up`, its simctl stand-in). They move once isomer's proof shoot passes on juicebox
   through the entry point and Xcode's own simctl, within the pictures' tolerance. At that point Nimbus
   points all three sizes at `local/juicebox:3`, without `appleFiles`, since juicebox carries its own
   runtime. The workflows move to the entry point and simctl in the same step.

## The hard classes

Each class needs the same three things: what juicebox has to do exactly, how parity is proved, and what is
still open.

### A. "macOS accepts it": launch checks and sign-parity

Jobs: visor `alpha-launch` and `release-launch`; nimbus and shireworks `sign-parity`.

What they check:
- `codesign --verify --deep --strict`;
- `spctl --assess`;
- `stapler validate`;
- a real `open` of the app.

What juicebox needs:
- Apple's own Security framework, `syspolicyd`, `amfid` and the trust settings, running as on a Mac. In
  Darling today they run, but the kernel side of code signing (AMFI, CS flags, the code directory checks at
  exec) is Darling's, not Apple's.
- `stapler validate` needs Apple's server: without a network it fails here (exit 68). Offline, `spctl`
  tells whether the ticket is stapled: with nothing cached it refuses the app without. Other lookups go to Apple's
  servers, through the job's egress.

Proof of parity:
- Build a corpus of artifacts, each with its verdict on a Mac VM:
  - correctly signed and notarized apps;
  - one that is signed but not notarized;
  - one with no signature at all;
  - one with a binary changed after signing;
  - one with a nested framework changed;
  - one with an expired or revoked certificate;
  - one with the wrong entitlements.
- juicebox must give the same verdict and the same exit status for every artifact.
- The corpus runs on every juicebox image change.

Where it stands (2026-12-28, burndown.md's S72): ten apps get a Mac's verdicts and exit codes from `codesign`, `spctl`
and `stapler`: notarized, changed program, changed `Info.plist`, a file added, no signature, ad hoc, no ticket,
quarantined, and Apple's own. `tools/calls/gatekeeper.sh` repeats the part that needs no notarized app. Not tried: a
changed nested framework, an expired or revoked certificate, wrong entitlements. The checks at launch are a Mac's since S88.
- The release jobs move only after the corpus has passed and one real release has shadowed cleanly.

### B. Release builds made with Xcode itself

Jobs:
- isomer and playground `release-apple`;
- the Alpha half of isomer and playground `apple-mac`, which needs Xcode's icon rendering (`actool`).

What juicebox needs: `xcodebuild`, `actool`, `ibtool` and `assetutil`. These reach for CoreSimulator and
CoreImage, which is already the hard part for Visor's build.

Proof of parity: rules_applecross's `tools/xcode_equivalence.py` compares an IPA built in juicebox with the
same commit's IPA built in a Mac VM. Visor's IPA has cleared that bar once. Each of these jobs must clear it
for every shadowed release, not only once.

### C. Pictures compared pixel for pixel

Jobs:
- visor `proof-mac` and `screenshots/pictures`;
- isomer and playground `apple-mac`;
- the picture half of nimbus, shireworks, overcast and github_drive `verify`;
- the iOS simulator proofs.

What juicebox needs: every frame is drawn by Apple's frameworks. On a Mac VM the last step, Metal on the GPU,
is Apple's paravirtual device. In juicebox it's mtlvk, Metal on Vulkan, which may round, blend or sample
differently. CoreText's glyphs are drawn on the CPU and should match already.

There are two routes; Logan picks one per repo:
1. **Agreement.** Make juicebox's pictures match the VM's within the comparison's tolerance (the "second bar"
   in juicebox's notes). Work is in mtlvk, plus software fallbacks where exactness matters more than speed.
2. **A new baseline.** Show that juicebox's pictures are:
   - deterministic: identical across 20 runs;
   - correct: reviewed side by side with the VM's.

   Then switch the baseline once, at a release. From then on, proofs compare juicebox with juicebox.

Either way, the shadow runs record both the VM's and juicebox's pictures and the difference between them, so
the choice is made on data.

### D. Jobs that test real Xcode

Jobs: rules_applecross `local_smoke_tests`, `rbe_smoke_tests` and `multi-platform_rbe_smoke_tests`.

juicebox runs Apple's own Xcode binaries, so these test real Xcode. The difference is the system under it.
Parity means the same outputs as on the VM, checked with `xcode_equivalence.py`, which already lives in that
repo.

### E. iOS simulator with Safari

Job: p2prc `proof`.

What juicebox needs:
- WebKit in the simulator, including its JIT or its no-JIT mode;
- the simulator service protocol (boot, screenshot, input), which is planned with Nimbus anyway.

Parity is as in class C.

### F. Windows

Jobs:
- isomer `container-windows`, `populate-windows` and `verify-windows`;
- swift_sql `tests-windows`;
- isomer_hermetic_toolchains `tests`.

These need Nimbus's `wine` image (not built yet) and Swift's Windows toolchain under Wine.

Proof of parity: test results match GitHub's Windows runner for 20 runs. Anything that fails only under Wine
is a Wine fix or a documented skip, never a silent one.

### G. Android

Six jobs: emulator jobs and screenshots, onto Nimbus's Waydroid image. The image exists but has no CI label
yet. Pictures differ from the emulator's renderer, so this is class C's choice again.

### H. Web

Four jobs. They go onto Chromium, using Chrome for Testing from the isomer-ci image, which is ready.

### I. Release signing and notarization

Jobs: visor, isomer, playground and p2prc `alpha` and `release`, and every other job that signs, notarizes or
staples with a release key. They are all already Linux jobs (rcodesign, build_tools `sign apple` and
`sign android`).

Where the keys come from (Logan, 2026-12-11): release keys reach the CI jobs that need them through Nimbus's
secret service, and never reach agents', sessions' or people's leases. Nimbus's policy:
- each repo's signing jobs live in their own workflow file, such as `release.yml`;
- the CI grant for a key names that file, the job, the refs (`main` or `v*` tags) and the events;
- Nimbus #424 stops a CI secret from also reaching ordinary leases.

Moving these jobs:
- a repo whose signing jobs share a workflow file with other jobs first splits them out into their own file;
- the job then moves like any other, shadowing first. Signing produces new signatures each run, so parity
  means:
  - the same signing identity and entitlements;
  - the same files apart from signatures and notarization tickets;
  - class A's verdicts on the signed artifacts.

## Public repositories

Public repositories also change policy here. Running every job in Nimbus containers supersedes the 2026-11-15
rule that public app repositories run purely on GitHub. Visor's workflows still say "GitHub runners only".
AGENTS.md's CI section needs Manager's update when the first public repo cuts over.
