# The UI test's failures on a long-lived lease (2026-12-09)

`tools/uitest`'s XCUITest failed one or two runs in six on lease 9a95ac17, on every build tried (main included). Two
kinds, and one cause they share as far as it was measured.

## What fails

1. **launchd (the boot's process 1) ends by SIGTRAP** a minute or two into a boot (its zombie's wait status 133:
   signal 5, with core), after ordinary lines in its log (a child reaped, a spawn deferred). Every process of the
   boot goes with it; the test never answers.
2. **SpringBoard ends** as the test runner is launched: xcodebuild says "Simulator device failed to launch
   dev.juicebox.CounterUITests.xctrunner … The system shell probably crashed" (NSPOSIXErrorDomain 64, Host is
   down). The simulator's log has SpringBoard's last line, backboardd going on ("System app disconnected") and a new
   SpringBoard after.

## When: once Linux's PIDs have wrapped

| lease state | UI boots | failures |
|---|---|---|
| before Nimbus' restart: 20 M+ tasks made (psynch-stress, thread-ports), PIDs wrapped ~5 times | ~30 | 1-2 in 6, launchd lost twice |
| after the restart (same disk, same binaries), no wrap | 31, plus 6 cycles of screens + a Visor build | 0 |
| `pid_max` 40000, so PIDs wrap every boot | 37 | launchd 2, SpringBoard 1 |

Which PIDs: the lease's (Linux's, in darlingserver's namespace), not Darwin's. On this kernel (6.18) `pid_max` is
kept per PID namespace, and Darling's namespace, made fresh at each boot, has its own (4194304): lowering the lease's
`/proc/sys/kernel/pid_max` wraps the Linux PIDs and TIDs that darlingserver keys its registries by (`_map`, by Linux
ID), while the Darwin PIDs of a boot never come round. **Repro:** `echo 40000 > /proc/sys/kernel/pid_max` on a lease
that has passed 40000, then `tools/harness/ui-watch.sh tools/harness/runs/uitest-catch.sh 15 3`. (To wrap Darwin's
PIDs instead: `nsenter -t <launchd's Linux PID> -p -m sh -c 'echo 4000 > /proc/sys/kernel/pid_max'` during a boot;
launchd is the `mldr` whose `NSpid` line ends in 1. Below about 2000 the boot runs out of IDs for its threads.)

**Where launchd ends:** a trap in libdispatch, `_dispatch_kevent_merge` (from `_dispatch_event_loop_merge`,
`_dispatch_kevent_worker_thread`, `_pthread_wqthread`), on a kevent worker thread: libdispatch was given a kernel
event for a source that was gone. (Symbolized from `tools/harness/sigtrap.bt`'s stack with `atos -o
/usr/lib/system/libdispatch.dylib -arch arm64e -l <its base>` in a boot; the bases are the cache's, fixed.)

**Fixed on the way (patch-pid-reuse.py):** when Darwin's PIDs do wrap, a process given the PID of one whose death
darlingserver had not handled yet hung for ever at its first call: the server still held the dead process, threw the
call away ("message PID != recorded PID") and answered nothing. Now, once Linux says the recorded process (or thread)
is gone, its death is handled on the spot and the caller takes its place. `tools/processes/proc-knotes.c stress`
(3000 children, 20 alive, each watched by a dispatch source, as launchd watches its jobs), with Darling's namespace at
`pid_max` 2000: before, it hung within the first thousand; after, 3000 of 3000 exits, each to its own source once, with
2707 PIDs used again. A boot only gets there after some 4 million processes, so this was latent, not the flake.

**Explained and fixed (2026-12-10): launchd's death is the kevent emulation's knote table filling.** It was not
PID reuse as such: first simulator boots (`screens`) on a fresh lease die the same way, about one boot in four. The
emulation's workqueue (darling-xnu, `kqueue/kevent_qos.c`, x86Sim's code) remembered each knote's QoS and workloop in a
table of 1024 per process. A simulator's launchd watches every process with two proc knotes and has some 860-880 of
them alone by the middle of a boot, besides its ports and timers: the table filled. From then on a new knote went
unrecorded, so its event found no workloop and went to a plain kevent thread instead of the thread servicing launchd's
workloop; and liveness checks were off for the whole process. The workloop's servicer meanwhile cancelled the source:
libdispatch deletes a workloop's knote with `EV_DELETE|EV_ENABLE` and frees the unote at once ("unregistering from a
workloop is always safe": on XNU only the servicer gets a workloop's events). The kevent thread then merged the exit
event into the freed unote: the trap above. (More processes, as under PID wrap, means more knotes, sooner.)

Measured with tracefs uprobes (no debugger): libdispatch's `_dispatch_kevent_merge` in the baked shared cache (its
offset in `dyld_shared_cache_arm64e.01`, registered through `/proc/<a boot's mldr>/root/…`, the boot's mount
namespace), and applehost's `knote_disable`, `knote_delete` (the submitted change's flags from `x19`, the caller's
frames by walking `x29`), `wq_qos_record`, `wq_deliver` and the table's full branch; the unote's `du_state` (offset 16)
read at the delete and at the merge; `ipsw dyld a2s` named the cache's addresses. In the deaths: the knote was recorded
with a workloop, its exit event went out through `wq_deliver`, and the merge found `du_state` 0; the full branch had
fired in that launchd. A probe on every kevent change (`kevent_copyin_one`) hides it: timing.

**Fix** (darling-xnu `juicebox`, "knotes in a hash that grows"): the knotes are in a hash that grows (by ident, and by
the shared kqueue's ident for a workloop's timers), so none goes unrecorded; a knote that is not recorded is not live
and its events are dropped, with a line on stderr should memory for one ever run out; and the manager checks liveness
and looks up the workloop in one step under the lock (checked apart, a knote deleted between the two came out live
but with no workloop). Screens boots alternating on one lease: 0 launchd deaths in 30 with the fix (10 of them with
#99's GPU-client teardown back on top, which made the deaths likelier before) and 2 in 10 without; 7 in 28 without
over the day's runs.

**Still open: SpringBoard's end, and launchd under Linux-PID reuse proper.** The notes from 2026-12-09, for when they
are taken up again:
- UI boots under a Linux-PID wrap, with darlingserver's dropped calls now logged as errors, and `sigtrap.bt` running.
- What darlingserver keys by Linux ID: its registries' `_map` (a new entry with a reused Linux ID overwrites the stale
  one, which then can't be unregistered and stays in `_nsmap`), the thread constructor's TID search (it skips Linux
  TIDs that are registered, a stale one included), and signals sent to a stale thread's Linux TID (`tgkill`).
- XNU keys a process knote by the proc itself; a generation kept beside the PID would make reuse safe there.

**For CI:** a job's lease is fresh and makes far fewer than `pid_max` (4194304) tasks; a lease that ran the thread
stress tests should be rebooted before UI work. `tools/harness/boot-run.sh` says so at each boot: a warning when the
lease's PIDs have wrapped (tasks made since it started, from `/proc/stat`, past `pid_max`), and one when its disk is
over 90% full.

## Not the cause (checked)

- libkqueue's `abort()` in `linux_kevent_copyout` (EVFILT_MACHPORT, `recv()` = 0 on the knote's kqchan): some
  370-730 a boot, all in the second the boot is torn down (boot-run ends darlingserver first). Shutdown noise.
- Lease age as such (memory, slab, load, disk): flat over six heavy cycles after the restart.

## Found on the way

- iokitd's trace (`IOKITD_TRACE`, every GPU command, `/tmp/iokitd.err`) was on in every root and never emptied:
  5.3 GB, the lease's disk at 95%. It is off now (`make-root.sh`; `boot.sh` takes it out of an older root's plist)
  and on only for a boot with `IOKITD_TRACE=1`, emptied at each boot.

## Tools

- `tools/harness/runs/uitest-catch.sh`: the UI test with a watchdog (240 s); a run that fails or hangs leaves the
  simulator's log, CoreSimulator's, the processes and `sample` stacks in `/root/shots/ui-catch/<time>/`.
- `tools/harness/ui-watch.sh <run> <boots> <failures>`: boots in a row; launchd watched from the lease without a
  debugger (its wait status from its zombie), the boot ended at once if it goes. (A debugger on launchd slows every
  spawn into false hangs; applehost's fault reporter for `/sbin/launchd` ends launchd at its start.)
- `tools/harness/age-loop.sh <cycles>`: screens, a Visor build and the UI test, with what a lease may pile up.
- `tools/harness/sigtrap.bt`: every SIGTRAP with its stack (bpftrace).
