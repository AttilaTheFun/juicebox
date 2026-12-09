# Build time: where it goes, and cheap wins that leave the server's threading alone

Measured 2026-12-08 on Visor's iOS app (Visor's checkout at the commit `tools/harness/setup.sh` pins, Bazel 9.3.1,
`tools/ci/container_build.sh --config=drive --ios_multi_cpus=sim_arm64 //applications/visor_ios`, 1,649 actions),
built clean (`bazel clean`, repositories already fetched) in juicebox and on a Nimbus Mac VM. The multi-worker server
is parked (docs/per-processor-server.md), so nothing here changes how darlingserver runs.

## The same build, container and Mac VM

| | Mac VM (`xcode_27_2`, 6 CPUs, M5 Max) | juicebox (container lease, 8 CPUs) | container / Mac |
|---|---|---|---|
| wall time | 190 s, 202 s (two runs) | 292 s (271 s filling a cache) | 1.45-1.54 |
| Bazel's critical path | 124 s, 166 s | 187 s | 1.13-1.5 |
| CPU used | 740 s: user 594, system 146 | 1,228 s: user 899, system 329 | 1.66 (system 2.25) |
| CPUs busy on average | 3.9 of 6 | 4.2 of 8 | |
| processes started | | 11,241 (Linux's count; each Apple program is one or more) | |
| null build | 1 s | 1 s | |

(Mac CPU: `top -l 0 -s 2` sampled through the build; container CPU: the lease's cgroup, `cpu.stat`, sampled every 2 s.)

So one action runs at close to a Mac's speed (the critical path is 1.13-1.5 times), but the container spends two
thirds more CPU on the same work, most of the extra in the system (Linux) side, and keeps only half its CPUs busy:
the build's parallel part is where the time goes.

## Cache: the biggest win, and the one to check first

A Bazel disk cache filled by one clean build makes the next clean build **10 s, then 5 s** (from 292 s), with the
cache at 561 MB. In CI that's the remote cache Nimbus already serves to its Linux containers.

The question that makes it a win for juicebox beyond the one lease: do container builds and Mac VM builds share cache
entries? Juicebox's IPA is byte for byte the Mac VM's (the equivalence bar of 12-02), so their actions' inputs and
command lines may be the same, and so their cache keys. If they are, CI's Mac builds fill the cache the containers read
and the other way round. Being measured: a cache filled on the Mac VM, read by a clean build in the container (its hit
rate and time).

**Measured: they do.** The Mac VM filled a disk cache with one clean build (200 s, 559 MB), which was sent to the
container lease; the container's clean build from it took **14 s (Bazel: 12.7 s, critical path 2.0 s)** where it takes
292 s without: `1649 processes: 863 disk cache hit, 744 internal, 42 darwin-sandbox`. So 863 of the 905 actions that
run a program (95%) were the Mac's, and the 42 left ran in the container. A container builds what CI's Macs have
built in seconds, and the other way round.

## Where the container's time goes

- **Not darlingserver.** Sampled through a clean build, the server used 53 s of the container's 1,327 CPU-seconds
  (4%): a median of 0.11 of a CPU, above 0.8 of one only 3% of the time. The single-threaded server isn't what a
  build waits on, so making it multi-worker (parked) would have bought builds little.
- **Bazel's darwin-sandbox.** The same clean build with `--spawn_strategy=local` took **202 s** (Bazel: 201 s,
  critical path 158 s) where it takes 247-292 s sandboxed, about the Mac VM's own time with its sandbox. Its CPU fell
  less (1,148 s, of it system 328 s), so the sandbox costs mostly waiting: it makes a tree of links for each action, and
  every path goes through the emulation's path translation. (One run; clean builds here vary by about 25 s.)
- What's left is the build's own processes: 13,400-15,500 processes a clean build, and twice the Mac's system CPU.

## Cheap wins, measured, none touching the server's threading

| | what | measured | cost |
|---|---|---|---|
| 1 | **One Bazel cache for CI's Macs and the containers** | a container's clean build from a Mac VM's cache: 292 s to **14 s**, 95% of actions hit | point the containers' Bazel at the cache CI already fills (its address and key in the image's or the job's bazelrc); a container needs to reach it |
| 2 | **No darwin-sandbox in containers** (`build --spawn_strategy=local` in the image's bazelrc) | clean build 247-292 s to **202 s** (n=1) | a lease is already a throwaway sandbox; what's lost is Bazel catching undeclared inputs, which CI's Mac builds (sandboxed) still catch |
| 3 | a cache in the lease (`--disk_cache`) where there's no shared one | a clean rebuild 292 s to 5-10 s | disk (560 MB for Visor) |

With 1 and 2, a container build is the Mac VM's speed when it's new work and seconds when CI has built it.

Decided (2026-12-09):
1. Nimbus writes its server's read-only cache into tester's `~/.bazelrc` in leases of the juicebox image (as it does
   for its Mac VMs' runner), reached over the container's network.
2. Not the image's default: in Logan's CI the darwin-sandbox is the check for undeclared inputs. A named config
   instead, `--config=nosandbox`, for interactive and agent builds.
3. A disk cache in the lease, `--disk_cache=~/.cache/bazel-disk`.

2 and 3 are in the image's system rc, `/etc/bazel.bazelrc` (`tools/harness/bazel.bazelrc`, put in the root by
`setup.sh`). The regression's Visor build turns both caches off: there the build is the test.

## Found on the way

- Bazel's JVM crashed once in about seventeen builds: SIGSEGV in `Thread.start0` while making a thread. Found and
  fixed in #75: the emulation's table of TSD bases filled up over the server's life (`tools/threads/tsd-table.c`).
