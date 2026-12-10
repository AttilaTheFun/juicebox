# Debugging in the container: lldb and ptrace (2026-12-09)

A CI that can't debug a crash is limited, so this is what a debugger needs of the kernel, measured against a Mac VM
(Nimbus `xcode_27_2`, macOS 27.0.1). Each check is in `tools/calls`, with its Mac answer in its header, and
`tools/harness/runs/tracing.sh` runs them all (also in `regression.sh`).

| check | Mac | container before | container now |
|---|---|---|---|
| `ptrace.c`: PT_TRACE_ME, then exec: one stop (SIGTRAP), continue, the child's output | right | the child ends by SIGTRAP | right (root and tester) |
| `lldb-check.sh`: lldb launches a program to a breakpoint | right | "Attach failed" after 30 s | right |
| `lldb-check.sh`: lldb attaches, backtrace through `work` | right | "Attach failed" after 30 s | right, frame for frame as on the Mac (`__semwait_signal + 8`, `nanosleep`, `usleep`, `work`, `main`, dyld's `start`) |
| `lldb-check.sh`: detach, the program goes on | | "Detach failed" | right |
| `dyldinfo.c`: TASK_DYLD_INFO names dyld's image list | right (version 17, 81 images) | 0x100000011 | right (version 17, 81 images) |
| `cancel-msg.c`: pthread_cancel ends a thread waiting in mach_msg | right | waits for ever | right |

## What was wrong, and where it is fixed

The Darling side is in `patch-tracing.py` (run by `install.sh`), applehost's in `applehost.c`.

1. **PT_ATTACHEXC's stop never reached the debugger.** The emulation sent a real SIGSTOP. Linux stops a process for
   that without running any handler, so darlingserver never saw it and it never became the Mach exception
   (EXC_SOFTWARE, EXC_SOFT_SIGNAL, SIGSTOP) that debugserver waits for. Now the stop is a real-time signal of
   Darling's (`SIGNAL_SIGEXC_STOP`), which the signal handler takes as a SIGSTOP sent by a process. Exception mode
   is turned on before the stop is sent. A target that was stopped (spawned suspended, or by job control: a real
   Linux stop) is let go to take it, and the kernel runs the stop's handler before any of its code. Its stop says so,
   and the process suspends its own task before it reports the stop, so it stays held after the debugger's answer
   until a `task_resume` (XNU keeps a suspended task's suspend count; lldb's launch resumes it that way).
2. **lldb took its own breakpoints for single steps.** On arm64, XNU gives a `brk`'s EXC_BREAKPOINT its PC as the
   subcode, and lldb reads 0 there as a single step. darlingserver gave 0. Now it gives the PC.
3. **A thread stopped in a system call showed applehost's registers**, frames above 2^46 that lldb could not
   unwind. Now the debugger sees (and may change) the program's registers at its trap: applehost's
   `user_state_hook` answers from the call in progress, which it now always records. A call that dscbake's shared
   code makes as the trap goes on at the stub's return (where its `br x17` went), so frame 0 is in libsystem_kernel,
   as on a Mac.
4. **TASK_DYLD_INFO pointed at nothing.** dyld tells the kernel where its image list is by passing the list itself
   (`dyld_all_image_infos`, 368 bytes) to PROC_INFO_CALL_SET_DYLD_IMAGES. applehost read it as an {address, size}
   pair, so the server answered with the list's first words. An attaching lldb found no images ("No executable
   module"), and so would anything else that asks a task for its images.
5. **pthread_cancel never ended a Mach receive in the shared queue.** XNU's `__pthread_markcancel` aborts the wait,
   the trap returns MACH_RCV_INTERRUPTED, and Apple's `mach_msg()` passes that on or receives again. Here the receive
   waited on a futex in the thread, out of the server's reach. debugserver's detach cancels and joins its exception
   thread, so it hung. Such a wait is now abortable (`pthread_abortable_syscall`): the mark ends the wait under way,
   as `thread_abort_safely()` does. A wait that begins after the mark goes on, as it does on a Mac (`cancel-msg.c`).
6. **The cancel slot was in two places per thread.** Under applehost, darlingserver was told the program's pthread
   (or the kernel side's, for the main thread) while the emulation looked in the TSD it runs with. So pthread_cancel
   ended no blocking wait of a program's thread at all (darlingserver saw nobody waiting). Now both use the current
   TSD's slot, which the thread itself registers.
7. **PT_TRACE_ME's signal stops did not exist.** A traced process (not in exception mode) stops at a signal and its
   tracer's wait reports it, and PT_CONTINUE delivers the signal it is given. Linux stops a process only with
   SIGSTOP, so darlingserver now keeps which signal a stop is for (a new call, `ptrace_stop`, last in the list), for
   each thread that stopped, in order: two threads signalled at once each have their stop reported, one after the
   other. The tracer's `wait4` reports that signal, and every stop of a child it traces (SIGSTOP for a real stop:
   `kill -STOP`, job control); a stop of a child it does not trace, not asked for, is passed over. Exception mode
   (PT_SIGEXC) lasts across exec, as on XNU, so a traced process that asked for it is not ended by its exec's SIGTRAP.

## Not yet

- **PT_ATTACH (not EXC) by a process that is not the target's parent** is refused (ENOTSUP): Linux reports a stop
  only to the parent, so that tracer's wait could not see it, and the target would stay stopped. By the parent it
  works, and later signals stop the target once it knows it is traced (a stop for its tracer, a SIGTRAP). macOS has
  deprecated PT_ATTACH, and lldb does not use it.
- **applehost's fault reporter** (`<root>/private/var/db/applehost-faults`) crashes on lldb's breakpoint trap while
  it reports it. Leave it off while debugging.

## Crash reports (2026-12-09)

A crash in CI is only useful with its report. On a Mac (Nimbus `xcode_27_2`) a program that crashes leaves
`~/Library/Logs/DiagnosticReports/<name>-<date>.ips` within 2 s: Apple's ReportCrash writes it, with the exception,
the crashed thread (by its queue, `com.apple.main-thread`) and its frames, symbolicated to file and line. In the
container nothing was written. `tools/calls/crash-report.sh` checks it, on demand: `JUICEBOX_CRASH_REPORTS=20 bash
tools/harness/boot-run.sh tools/harness/runs/crash-report.sh 400`. It is not in `regression.sh` while system jobs still
crash-loop at boot (below): ReportCrash then throttles, and a run's report may not come. It goes back in once it
passes reliably.

| `crash-report.sh` (crasher.c's bad pointer) | Mac | container before | container now |
|---|---|---|---|
| the program ends by SIGSEGV | right | right | right |
| a report in DiagnosticReports | right, within 2 s | none | right |
| exception `EXC_BAD_ACCESS ... at 0x10`, termination `Segmentation fault: 11` | right | | right |
| the crashed thread's queue `com.apple.main-thread`, first frame `crash_here` at `crasher.c:13` | right | | right |

How a Mac does it, and what the container lacked (all in `patch-crash.py`, run by `install.sh`, and `applehost.c`):

1. **launchd gives every process the reporter's port** as its exception port for EXC_RESOURCE and
   EXC_CORPSE_NOTIFY (measured on the Mac: mask 0x2800, behavior identity-protected with
   MACH_EXCEPTION_BACKTRACE_PREFERRED), through posix_spawn's exception-port action. The emulation's posix_spawn
   didn't do that action, and darlingserver refused the backtrace-preferred flag, which its XNU predates.
2. **The kernel tells that port of a crash once the process is dead**, as a corpse: EXC_CRASH is offered first (no
   one takes it on a Mac), then EXC_CORPSE_NOTIFY with the crash information (XNU's `populate_corpse_crashinfo`:
   exception codes, PID, path, the exit reason...), which the reporter maps with `task_map_corpse_info` before it reads
   the corpse's threads and memory. A Linux process can't be kept once dead, so here the corpse is the dying process,
   held: the emulation's signal handler, about to let a crash signal (SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGABRT,
   SIGFPE, SIGSYS, SIGQUIT, SIGEMT) take its default action, asks darlingserver first (a new call, `crash_notify`),
   which does the above and answers when the reporter has, or when the time is up. Never for launchd.
3. **What the reporter asks of the corpse** that darlingserver refused or answered wrong: `mach_port_kobject` (only
   on debug kernels in its XNU), `ARM_THREAD_STATE` without its header (every register one along),
   `ARM_EXCEPTION_STATE64` (far, esr) and `ARM_PAGEIN_STATE`, and CoreSymbolication's exception port
   (EXCEPTION_STATE_IDENTITY_PROTECTED).
4. **Thread names and queues.** A thread no one named showed Linux's name, `mldr`; the main thread's dispatch-queue
   slot was the kernel side's pthread's, which is always empty. Now no name, and Apple's pthread's slot (applehost,
   at bsdthread_register), so the report (and lldb) names the queue.

**The switch, off by default:** `JUICEBOX_CRASH_REPORTS` in the boot's environment (`boot.sh` passes it on): a
number is the seconds a crashing process waits for its reporter (20 is a good one); unset or `0`, off, as before.
Only crashing processes make the call.

**Why off: the boot's own crashes.** In its first minute a boot has system jobs that crash, and always did, silently:
cryptexd four times until the device tree's `/chosen` (below), geod again and again until `hw.product` (below), and
CleanupPreparePathService. With reports on, each is reported:
ReportCrash falls behind, some reports outlast the hold, and their ReportCrashService then spins on the dead process
for a minute and more. Measured, 300 spawns of `/usr/bin/true` after the boot: 1.7 s off, 4.5-4.9 s on. ReportCrash
also throttles ("Too many events in rapid succession!" in its log): a crash during or just after the storm may get
no report. The faults are follow-ups (CleanupPreparePathService; cryptexd's, geod's and avconferenced's are fixed); the default goes on
once they are gone.

**A report that won't come is said** in darlingserver's log (`<prefix>/private/var/log/dserver.log`), one line naming
the process: `crash report: crasher (pid 4274, signal 11): no report, its reporter did not answer in 20 s`, or
`... no reporter took it` (none set, or ReportCrash refused it).

**Getting a report out of a lease:** the user's are in `<prefix>/Users/tester/Library/Logs/DiagnosticReports`, the
root's in `<prefix>/Library/Logs/DiagnosticReports` (`<prefix>` is `/root/.macos-prefix`). A report is a JSON header
line and a JSON body; `plutil -extract exception.type raw` in the container, or `python3` on the lease, reads it.

**darlingserver with crash reports on.** It died now and then (measured: 0 deaths in 24 short boots with reports off,
one every 1-18 with them on). ReportCrashService reaches paths of the server a guest could always reach but few did.
Closed (patch-crash.py): `thread_terminate` of a process's thread (CoreSymbolication's thread ends itself so) went to
a hook for the server's own kernel threads, which threw; an interrupt exit with no signal frame left freed the thread's
default state; a task dying while held hit an assert; a dying thread was suspended or resumed. The hold's timeout is a
deadline on the thread (the kernel's wait for the reply takes it), no timer of its own. Still open: a thread that ends
itself carries on here (XNU's never returns), and one death followed such a call; next.

**Not yet:** the report's `cpuType` reads `00000000` (a Mac's: `ARM-64`; `sysctl.proc_cputype` and
`PROC_PIDARCHINFO` answer right in the container, so it comes from somewhere else). A simulator app's crash is not
measured yet.

## Jobs disabled in juicebox

Some system jobs crash again and again in the container, which costs processor time and, with crash reports on, makes
ReportCrash throttle. darlingserver says each one (`crash loop: <name> crashed 3 times within a minute`, reports on or
off) and `boot-run.sh` prints it as a WARNING after the boot. `tools/harness/disabled-jobs.py`, run by `boot.sh` at
every boot, keeps the ones it can off with launchd's own overrides (`<prefix>/private/var/db/com.apple.xpc.launchd/
disabled.plist` and `disabled.501.plist`, as `launchctl disable` writes them; `launchctl print-disabled system` shows
them; `--remove` takes them out). Each line there has its job's symptom; once the fault behind it is fixed, the line
moves to the script's `FIXED` list, whose overrides are taken out at every boot (a prefix keeps what earlier boots
wrote).

| job | symptom (local/juicebox:2, 2026-12-09) | kept off? |
|---|---|---|
| `com.apple.privatecloudcomputed` (gui/501) | SIGTRAP soon after it starts, again and again | yes, by the override |
| `com.apple.mobileactivationd` (system) | SIGTRAP after "libMobileGestalt: invalid product id '(null)'" and "cannot find io registry entry for IOPMUPrimary", every 10 s | yes: launchd starts it on demand though disabled, so it is also booted out at boot (`dev.juicebox.bootout`, from `disabled-jobs.py`) |
| `com.apple.rtcreportingd` (system) | SIGTRAP, again and again | no: seen looping in some boots; not booted out yet |

Also seen looping now and then: the speech synthesizers' audio units (KonaSynthesizer, MacinTalkAUSP, MauiAUSP,
SiriAUSP, WardaSynthesizer: SIGABRT), cloudd (SIGABRT) and intelligencetasksd (SIGTRAP, in a regression's simulator
boot). Measured with the bootout (3 boots, reports on): the
crash-report check passed once; geod and avconferenced still looped, and ReportCrash throttled (both fixed since).

**geod, fixed.** It trapped at every start (SIGTRAP, every 4-7 s) because MobileGestalt answered its ProductType
with nil: GeoServices reads the device's product type, name, version and class as it starts and force-unwraps each.
MobileGestalt takes ProductType from `sysctl hw.product`, which macOS 27 has beside `hw.model` (both `VirtualMac2,1`
on a virtual Mac) and the emulation lacked. applehost now answers it; geod starts once and stays up
(measured: 5 boots with reports on, no geod crash; before, one every 4-7 s).

**avconferenced, fixed.** (Its job is the LaunchAgent `com.apple.videoconference.camera`, which is why no bootout by
its own name found it.) It crashed at every start, a NULL read 0.25 s in: its hardware settings ask for the model by
number, `{ CTL_HW, HW_MODEL }`, which the emulation does not have, and compare the string they never got. applehost
now answers `hw.model` and `hw.machine` by number as by name (and `hw.machine` as a Mac's, `arm64`, not Linux's
`aarch64`). Found with applehost's trace (`applehost-verbose`: its last calls and the fault's backtrace), because
ReportCrash's report of it has no threads and lldb, attached to a running process, is not told of its crash.
Measured: 4 boots with reports on, avconferenced started once each and stayed up; before, a crash every 10 s. In
those 4 short idle boots no job crash-looped at all; the speech synthesizers' audio units still do now and then (seen
again in a regression's busier boots). Each boot still has one crash of CleanupPreparePathService and one of
CarbonComponentScannerXPC.

**cryptexd, fixed.** It panicked at every start (SIGTRAP, four times a boot until the override kept it off):
libimage4, as the process starts, reads how the system was booted from the device tree, and the container's had no
`/chosen` ("failed to get chosen node"), then no `/defaults`, then no `/chosen/manifest-properties`. iokitd now has
them, with a virtual Mac's values (macOS 27.0.1); what is a machine's own there (its chip's unique id, nonces,
digests) is zeros of its size. Next cryptexd aborted on `FSIOC_GET_GRAFT_INFO` ("Failed to copy grafted system
cryptexes": the emulation's ENOTTY): applehost answers it as for a volume with no grafts, which is the container's
case (the OS cryptex's files are part of the root). cryptexd now starts once at boot, makes its
`/private/var/run/com.apple.security.cryptexd` and exits, as it does on a Mac; its override is gone (`FIXED`).
Measured, with its override gone: 8 boots (3 idle, and the 5 of a full `regression.sh`, which passed), no cryptexd
crash; before, 4 a boot. (With applehost's trace on for cryptexd, libkqueue aborted it once as it exited, a filter's
copyout failing: not seen untraced; open.)

Next: the faults themselves ( mobileactivationd, CleanupPreparePathService and
the rest), each its own item. The "libMobileGestalt: invalid product id '(null)'" line that mobileactivationd and
many others log is another missing answer: a Mac's device tree has a `product-id` under `/product`, the container's
none.

**mobileactivationd: stays booted out.** Traced with `/chosen` in place, it traps at start after asking IOKit for the
`BootPolicy` service (a virtual Mac's AppleVPBootPolicy). With such a service registered, it opens its user client and
traps on method 0's empty answer. On a Mac that user client refuses programs without Apple's private entitlement
(`kIOReturnNotPermitted`, root included), so its answers can't be measured from outside, and a guessed answer would
not be a fix. The override and the bootout keep it from looping. If it ever matters, the way on is to read how
mobileactivationd takes method 0's reply apart (decompiling Apple's code is allowed for juicebox, unlike for Apple
Cross) and answer in that form.
