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
