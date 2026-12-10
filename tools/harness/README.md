# The harness: booting the container and checking it

What every change here was checked with, kept in the repository so that a lease that runs out takes nothing with it
(the first harness lived in a lease, and did, on 2026-12-08).

**A lease**: `container_lease {image: "juicebox", cpus: 8, memory_gb: 16, disk_gb: 120, ports: [9099]}`, then, as root:

```sh
cd /root/juicebox && git fetch -q origin && git checkout -q origin/main -- tools/harness   # (an older image's checkout)
BRANCH=<branch> bash tools/harness/setup.sh        # build and install the branch; the UI test, Bazel, Visor
bash tools/harness/setup.sh receive /root/ref &     # then, on a Mac VM: bash refs.sh <the lease's forwarded port>
```

**The references** are a Mac VM's screenshots of the same simulator screens. They are not kept in this repository
(they show Apple's interface); `refs.sh` takes them again in about five minutes, and a private copy may be kept in
Nimbus' storage.

**Booting**: `boot-run.sh <run script> <seconds> [marker]` puts a run script where the root runs it once at boot
(`runs/`: `screens.sh`, `xloop.sh` for `/Users/tester/xloop.sh`, `uitest.sh`, `visor-build.sh`) and waits for it.
`TASKSET=0-5` holds the boot to those processors.

**The regression**: `regression.sh`, about 25 minutes: thread and call tests both ways, the three screens against
the Mac VM's (`compare.py`), Visor's clean build with the container's processor time, and the XCUITest.

**Measuring a change**: compare two builds in one boot, swapping them every few seconds, with an A/A of the same
build first for the noise; start each sample in a fresh shell (a long-lived shell keeps what it decided at its own
start); time nothing in a boot's first minute; and note `/proc/loadavg` beside every number (docs/process-start.md).

**A flake's A/B**: `ab.sh <run script> <rounds> <name>=<applehost>,<iokitd>...` boots the builds in turn, one boot
each, `rounds` times, under `ui-watch.sh` (so launchd's end is caught as it happens), and counts the boots whose
launchd ended (`/root/ab.out`). Alternating on one lease keeps what the lease has been through the same for both.
For a failure that shows in one boot in four, 10 boots a side tells little; give the fix 20-30 (docs/ui-flake.md).
