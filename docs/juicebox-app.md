# Juicebox.app: Mac software on Linux, from your own macOS

Logan (2026-12-13): an app that builds a Linux container image, and repackages a Mac app into a standalone Linux app,
"both from the same provided ipsw". It's distributed through Shireworks. It comes after the CI migration
([ci-burn-down.md](ci-burn-down.md)).

## The rule: nothing built from Apple's files is redistributed

Juicebox.app follows a game emulator's model: we ship the emulator, and each user brings their own disk image.

- **What we distribute is only our code:**
  - the app;
  - juicebox's runtime: Darling's forks, applehost, mtlvk on metal2vulkan, and juicebox-ci;
  - the recipes.

  Our repositories, releases, CI artifacts and crash reports contain no Apple bytes.
- **The user supplies Apple's files:**
  - macOS's restore image (IPSW), either a local file or downloaded from Apple's CDN on their own machine;
  - DMGs and XIPs: Xcode and the simulator runtimes, downloaded with their own Apple Developer account.
- **Everything built from them is the user's own and is never redistributed.** That covers:
  - the unpacked root;
  - a container image;
  - an app bundle.

  Each user builds their own on their own machine. Juicebox.app says so where it builds them and stamps it into each
  image and bundle: which macOS build it came from, and that it's for the user's own machines. Nimbus' local/ci:N
  images are this same model inside Logan's setup, and they stay in Nimbus' store.
- **Where users run what they build is up to them.** macOS's licence allows running it on Apple hardware. Logan
  (2026-12-15): "as long as we're not distributing the apple files ourselves it's up to the user and it's protected
  under the same grounds as emulators". So Juicebox.app builds images and bundles for any arm64 host, non-Apple
  hardware included, and says plainly that running them is the user's own licensing question.

## What it does

One input, two outputs.

```
  your IPSW ─┐                ┌─> a Linux container image   (CI, development: what local/ci:N is)
  your DMGs ─┼─> a macOS root ┤
  (Xcode,    │   (baked once) └─> a standalone Linux app    (from a Mac .app you drop in)
  simulators)┘
```

### 1. System files

1. **Verification:** a supported build, checked by its hash against the app's list, like an emulator's list of
   known-good BIOS files. An unsupported build is told plainly rather than half-working.
2. **Unpacking:** the system volume and the dyld shared cache come out of the IPSW, as `make-root.sh` does today.
3. **Baking:** `dscbake` prepares the cache for applehost, and a user is made in the root (`make-user.py`).
4. **Optional layers from the user's DMGs:**
   - Xcode, with its licence accepted on the user's behalf only after they confirm;
   - the iOS simulator runtime, with `bake-sim-cache.py` run over its cache;
   - Xcode's Metal toolchain.

The baked root is kept once per macOS build and feeds both outputs, so a fix to the runtime fixes both.

### 2. A Linux container image

The baked root, plus the optional layers, plus our runtime, on a Linux base. This is
[tools/image/build-ci.sh](../tools/image/build-ci.sh) moved into the app, with the same stages, checks and record:

- **Output:** an OCI image. The user loads it into Docker, Podman, Apple's container or Nimbus.
- **Runtime contract:** Linux Swift on PATH, `juicebox-ci` on PATH, mldr on the glibc juicebox is built with. The
  checks are build-ci.sh's `check` stage.
- **For CI:** the image is what a CI job runs in, `juicebox-ci up` then `juicebox-ci run -- <step>`, as local/ci:N is
  today.

### 3. A standalone Linux app

The user drops a Mac `.app` in and gets one Linux file that runs on its own, with no container and no boot.

1. **What the app needs:**
   - **statically:** the Mach-O load commands of the app and its embedded frameworks, plus their Info.plists and
     resources;
   - **dynamically:** a recorded run in the app's own juicebox, capturing what the app touches at run time: images it
     loads with dlopen, files (fonts, ICU data, plists), and the XPC and Mach services it looks up. The user can record
     more runs to cover more of the app.
2. **A trimmed root:**
   - only those images, taken out of the baked shared cache into a cache of their own (`dscbake`'s job, extended);
   - the files the recording saw;
   - only the daemons whose services it looked up, started on demand.
3. **Our runtime, embedded:** mldr, darlingserver, applehost and mtlvk.
4. **One self-mounting file:** a compressed filesystem with a small launcher, AppImage-style. The launcher:
   - sets the root up in an unprivileged user namespace, with no setuid helper: Darling's setuid `darling` gives way
     to a rootless start;
   - starts the needed daemons;
   - runs the app.

   The host needs only its kernel and its GPU's Vulkan driver, as a Proton game does.

**Expected sizes:** a few hundred MB for a command-line app (libSystem, Foundation); 1–2 GB for a GUI app (AppKit or
SwiftUI, Core Animation, Metal).

**Windows: the hard part.** A Mac app's windows have to appear as the host's own windows, one each, with input,
clipboard, resizing and HiDPI. juicebox draws one Mac desktop today, so a per-window bridge from WindowServer to
Wayland is needed. [WSM](https://github.com/mxhm11cr/WSM) (Apache-2.0) streams each Mac window out of a macOS VM into a
Windows window. Its in-macOS capture side is the part to study and borrow; only the output end changes, to Wayland
surfaces.

## Platforms

- **The app itself:** Isomer, so it runs natively on macOS, Linux and Windows. Its system files come from the IPSW,
  not from the machine it runs on, so it needs no Mac.
- **What it builds:**
  - **Container images and app bundles for arm64 Linux:** Asahi on Apple silicon, Snapdragon laptops, Arm servers,
    Nimbus.
  - **Windows on Snapdragon, through WSL2:** a bundle runs there unchanged, and WSLg turns its Wayland windows into
    Windows windows. A small `.exe` launcher installs or reuses a minimal WSL distribution.
- **Later:**
  - **A native Windows runtime:** applehost's kernel side on NT, with Apple code's `svc`s rewritten as `dscbake`
    already rewrites some instructions, a Mach server, and signals as SEH.
  - **An x86 sibling:** macOS 26 Tahoe, the last Intel release, on x86 Darling (x86Sim's line). That serves the
    gaming-PC goal.
  - macOS 27 has no Intel build, so x86 hosts can't run the arm64 bundles directly.

## Distribution

Through Shireworks' Applications tab, as Logan's other apps:
- releases are proposed with proof, and Logan presses Release;
- signing and notarising for macOS;
- builds for Linux and Windows.

The release holds only our code: the app and the runtime it embeds. The runtime's version is pinned per supported
macOS build.

## Order

After the CI migration:

1. **System files and "Build a container image".** build-ci.sh's stages in the app; the supported-build list.
2. **"Repackage a command-line app".** The dependency recording, the trimmed cache, the rootless launcher, the
   one-file bundle.
3. **"Repackage a GUI app".** The per-window Wayland bridge, input, clipboard; Windows through WSL2.
4. **Later:** a native Windows runtime; the x86 sibling.

## Open questions

- **Updates:** how a bundle follows the runtime's fixes. Rebuild it in the app, or ship the runtime as a separable
  layer the bundle picks up.
- **Recording:** how complete one recorded run is. Let the user add runs, and tell them what a missing image or
  service looked like when the bundle later fails.
- **Sandboxing:** the app's own entitlements and sandbox (camera, files, network) mapped onto the Linux side, or left
  open.
