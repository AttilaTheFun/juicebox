# A time-boxed trial of metal2vulkan as the GPU's host (plan)

Approved by Manager on 2026-12-08 after the JVM crash and the build-time doc; not started.

## What it is, and why

[steelbrain/metal2vulkan](https://github.com/steelbrain/metal2vulkan) (Rust, beta 0.2, active) compiles Metal's AIR
(a metallib) into Vulkan pipelines (compute, render, tessellation, tile, mesh: SPIR-V per stage) and offers the Metal
API itself on a Vulkan device (`metal2vulkan-runtime`). It refuses what it can't do exactly (a typed error naming the
feature) and records where its answer is near Metal's rather than Metal's. It's the translator under reims-vgpu
(macOS VMs with a virtual GPU on Linux and Windows) and WSM.

juicebox draws today either with Metal itself on a Mac (`metalhost/`, the bar of 12-02) or with mtlvk (x86Sim's
Metal-on-Vulkan host, `patches/mtlvk-*.patch`), which on Mesa's lavapipe makes actool's icons the Mac's to within 2
levels in 99.8% of their pixels. The question: does metal2vulkan get closer to a Mac, on more of what the simulator
and Apple's tools draw, than mtlvk, with no Mac anywhere?

## Licence: a separate component, not vendored

metal2vulkan is `GPL-2.0-or-later OR LGPL-3.0-or-later`; juicebox is GPL-3.0. Both are compatible, but per Manager it
stays a **separate component**: no metal2vulkan source in juicebox's tree. The trial builds a host program of its own
(in its own repository, or a lease-only checkout), depending on metal2vulkan through Cargo at a pinned revision, that
speaks juicebox's existing host socket protocol (what `metalhost/relay.py` and mtlvk speak). juicebox gains at most a
documented way to start such a host, the way it starts mtlvk or `metalhost` today.

## Steps (time box: two days)

1. **Coverage.** Run metal2vulkan's translator over the metallibs the simulator and actool actually load (the shaders
   `METALHOST_STORIES=1` names in a screens run and an actool run): which translate, which are refused and why.
   Half a day; if most are refused, stop and report.
2. **A host.** The smallest host that serves our protocol with `metal2vulkan-runtime`, enough for actool's icons
   first, then the simulator's screens. One day.
3. **Agreement.** actool's icons and Assets.car, and the three simulator screens, against the Mac VM's references
   (`compare.py`), on lavapipe and on a GPU lease if Nimbus has one, beside mtlvk on the same lease. Half a day.

The result is a table (coverage, pixel agreement, time) and a recommendation: switch, keep mtlvk, or use each where it's
better.
