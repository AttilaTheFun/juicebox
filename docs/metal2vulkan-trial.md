# A time-boxed trial of metal2vulkan as the GPU's host (plan)

Approved by Manager on 2026-12-08 after the JVM crash and the build-time doc. Run on 2026-12-09: **see Result at the end;
the plan's premise turned out wrong (mtlvk already is metal2vulkan).**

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

## Result (2026-12-09)

**The premise was wrong: mtlvk already is metal2vulkan.** x86Sim's mtlvk serves our protocol (VKMTL) with
`metal2vulkan-runtime`; its Cargo.toml takes `metal2vulkan` and `metal2vulkan-runtime` from `external/metal2vulkan`,
x86Sim's public fork of steelbrain's, into which x86Sim merges upstream every few days. So there was no second
translator to try: the question became whether a newer metal2vulkan than our pin draws closer to a Mac.

| | metal2vulkan in mtlvk | as of |
|---|---|---|
| our pin (the image's x86Sim, agent-sim's pin) | x86Sim's merge of upstream `0c9db4976` | 2026-11-24 |
| x86Sim's head (`462c0f7`) | x86Sim's merge of 1265 more upstream commits | 2026-12-07 |
| upstream master | `ff9c913fa`, another ~650 commits on | 2026-12-08 |

Licence: as it was. metal2vulkan reaches juicebox only through x86Sim's checkout, a separate component; nothing of it
is vendored. `metalhost/tee.py` and `metalhost/m2v_coverage.py` run its command, never its source.

**Coverage** (lease 9a95ac17, lavapipe; records of a screens run and a Visor build through `metalhost/tee.py`,
`TEE_ONLY=15,16,17,19`; a whole record is ~3 GB a minute):
- Functions (x86Sim's own `survey`, every function of the 830 distinct metallibs the two runs loaded): **829 of 830**
  compiled with our pin and with x86Sim's head alike; the one left needs a pipeline input (tile attachments), not
  a refusal.
- Pipelines (upstream master's `metal2vulkan` command, each distinct pipeline as the run described it): of the
  screens run's 609, the **194** whose two stages are in one library all compiled; 415 pair stages from two
  libraries (Core Animation makes a library a function), which the command can't take. The Visor build: 184 of
  184, and 188 over two libraries.

So the translator already covers everything these runs use; a newer one can't add coverage here.

**Agreement** (the three simulator screens against the Mac VM's references, `compare.py`, identical pixels):

| | home | settings | safari |
|---|---|---|---|
| mtlvk on our pin (today's regressions) | 25.6-26.0% | 97.2% | 90.4% |
| mtlvk on x86Sim's head | 26.3% | 97.4% | 90.4% |

Within noise (home's mean difference, 13.5, is the dim Maps widget either way); no error in either mtlvk's log.
A clean Visor build (actool's icons drawn by mtlvk, no cache) on x86Sim's head: exit 0 in 323 s (n=1), no error in
mtlvk's log.

**What a pin bump costs.** juicebox's two mtlvk patches don't apply to x86Sim's head: `mtlvk-vram-target-read` is
upstream now (the same change), and `mtlvk-imageblock-size` collides: x86Sim gave command 23 to
`C_CS_STAGE_IN_REGION`, the number our iokitd sends for the imageblock size. The trial renumbered it on the lease
(stage-in region 24); a real bump needs the imageblock command agreed with x86Sim (upstreamed, at a number of
theirs) and iokitd changed to match.

**Recommendation: keep our pin for now; no switch to make.** Bump with x86Sim when there's a reason (a fix we
need), after giving x86Sim the imageblock command so the protocol stops diverging. The open GPU work (the dim Maps
widget, pixel agreement on the software path) is in what mtlvk is asked to draw, not in metal2vulkan's coverage.
