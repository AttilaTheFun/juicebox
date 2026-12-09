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

The emulation and darlingserver know a process by its PID (darlingserver's registry, `lookupEntryByNSID`;
process knotes are set up by PID); after a wrap Linux hands a PID out again at once. Which lookup goes wrong is not
found yet: the trace of a SIGTRAP gives the trapping process's PID, and under reuse that PID is another program's a
minute later. **Repro:** `echo 40000 > /proc/sys/kernel/pid_max` on a lease that has passed 40000, then
`tools/harness/ui-watch.sh tools/harness/runs/uitest-catch.sh 15 3`.

**Known issue, not fixed (2026-12-09).** Likely suspects, where a PID stands for a process past its life:
- darlingserver's process registry, looked up by PID (`processRegistry().lookupEntryByNSID`), and its process kqchans
  (EVFILT_PROC knotes), set up by PID (`Kqchan::Process::setup`). XNU keys a process knote by the proc itself, not
  its PID; a generation or unique ID kept beside the PID would make reuse safe there.
- launchd's and runningboardd's own bookkeeping of jobs by PID, fed by those knotes.
Finding which one is a separate item.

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
