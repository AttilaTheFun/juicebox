# Design: a faster process start

Status: approved by Manager on 2026-12-08 as written (step 1's results are below); the work follows the plan.

## Where we are

Measured on 2026-12-08, the container held to its share of a Nimbus lease and a Nimbus Mac VM (`xcode_27_2`, 6
processors), the same test program on both (`posix_spawn` or `fork` + `execve` of `/usr/bin/true`, then `waitpid`, 300
times):

| | Mac VM | container (main + #59) | ratio |
|---|---|---|---|
| `posix_spawn` + wait of `/usr/bin/true` | 0.60 ms | 6.0–7.5 ms | 10–12x |
| `fork` + `execve` + wait | 0.81–0.92 ms | 5.9–7.2 ms | 7–8x |
| `fork` + `_exit` + wait | 0.27 ms | 1.15–1.26 ms | 4–5x |
| one round trip to the kernel (`mach_host_self` + `mach_port_deallocate`, a pair) | 0.2 µs | 57 µs | ~280x |
| `getppid` (a plain call, answered by applehost) | 0.09 µs | 0.27 µs | 3x |

Building, compiling and linking are at parity; a sandboxed Bazel action runs ten or more processes, so process start
is where a build loses 25% against a Mac VM of the same size.

A start of `/usr/bin/true` from a shell now makes 78 round trips to darlingserver (92 before #59): about 20 in the
forked child before it execs (check-in, its thread's ports, special ports, five Mach messages, `mldr_path`,
`checkout`), and about 58 after (`checkin`, `vchroot_path`, the code-signing registration, `set_dyld_info` three
times, `set_executable_path`, `set_executable_uuid`, `uidgid`, `started_suspended`, `get_tracer`, `task_self_trap`
and `mach_reply_port` seven times each, `mach_port_mod_refs` six, `mach_port_construct` five, 18 Mach messages).
At 28 µs each that is about 2.2 ms of the 6–7 ms. The rest: creating and tearing down the Linux process (`fork` alone
is 1.2 ms against 0.27), mldr loading applehost, page faults (9% of a start's samples), applehost's own code (10%),
and Apple's start-up code (13%).

## Step 1: where a round trip's time goes (measured 2026-12-08)

A program that asks the server for the host port and gives it back, in a loop, timed each second (`mach_host_self` +
`mach_port_deallocate`: two round trips), while the client and the server were moved between processors with
`taskset`:

| client and server | µs a pair |
|---|---|
| free to run anywhere (as always) | 43–48 |
| held to two different processors | 43–44 |
| **held to the same processor** | **8–11** |
| free, with an idle-priority spinner on every processor (no processor ever idle) | 32–36 |

So about four fifths of a round trip is the two processes being on different processors: the wake-up of the other
side, and the move of the work between processors. About a quarter of that is waking a processor that had gone idle
(the spinners keep them all awake, and take 12 µs off); the rest stays even with every processor awake. What the
server does for the call, and the client's nine Linux calls around it (`sendmsg`, `recvmsg`, three `rt_sigprocmask`,
two `gettid`, `getpid`, the trap's `rt_sigreturn`), together fit in the 8 µs that remain on one processor. In a
profile of the loop, the kernel's wake-up (`__wake_up_sync_key`) is the largest single cost on both sides (11% and
10% of samples).

What this changes in the options below: option 1 is no longer "a cheaper call in the server" but "keep a call and
its answer on one processor". Ways to try, cheapest first: let the client wait for the answer briefly without
sleeping, so that the processor it is on is still running it when the server replies; have the server answer a
client's short calls on a thread kept on that client's processor; and ask Nimbus whether its lease kernel can poll
before idling (the `haltpoll` cpuidle governor), which would take the idle part off every wake-up in the container,
not only these. Each is measured with the loop above before anything is proposed. Spinners themselves are not a
fix: they burn the host's processors.

### Where a `fork` goes

A program that forks a child which `_exit`s at once, and waits for it, in a loop (strace on it for 2 s, 181 forks;
perf over the machine for 5 s): about 2 ms a fork while traced, 1.2 ms untraced, against 0.27 ms on the Mac VM.

- **The machine is 85% idle during the loop.** A fork is not slow for want of processor time but because of what it
  waits for.
- **The child makes 18 round trips to the server before it can `_exit`**: its check-in (`checkin`,
  `set_thread_handles`), then Apple's libSystem re-initialising Mach in the child as it does on a Mac (`task_self_trap`
  twice, `mach_reply_port`, `thread_self_trap`, `host_self_trap`, `mach_sq_attach`, `mach_port_construct` twice,
  `set_thread_handles`, five Mach messages, `mach_port_deallocate`, `mach_port_mod_refs`). On a Mac each of these is a
  tenth of a microsecond; here each is a round trip of 20 to 45 µs.
- **The parent makes two**: one Mach message, and `fork_wait_for_child`, in which it blocks until the child has
  checked in (so that the child takes the parent's special ports as they were at the fork).
- In the child's 234 Linux calls, the round trips' own calls (`sendmsg`, `recvmsg`, `gettid`, `rt_sigprocmask`,
  `getpid`, `rt_sigreturn`) are 164.

What this changes: **2a as written saves little.** Only two of a forked child's 18 round trips are the check-in; the
other 16 are Apple's own post-fork code, which runs whether or not the child execs next and which this design
cannot skip without changing what a fork does. What 2a can still remove is the parent's wait: if the parent tells the
server about the child as it forks (the server takes the special ports then), the parent need not wait for the
child to check in. And **option 1 is worth more than estimated**: a start of a program from a shell is about 100
round trips (the 18 of the fork, the 2 of the parent, the 78 of the start), so keeping each on one processor, at
8 µs instead of 28 to 45, would take 2 to 4 ms off a start of 6 to 7 ms on its own.

### Revised order (approved by Manager, 2026-12-08)

1. Option 1, as experiments measured with the round-trip loop and the start-rate A/B: the client waiting briefly for
   its answer without sleeping; the server answering short calls on the client's processor; and the question to
   Nimbus about polling before idling.
2. 2b, the single start-up call.
3. 2a reduced to the parent not waiting for its child's check-in.

Conditions on 1 (Manager): a spin-wait is bounded to a short window (about one round trip at best) and then sleeps;
CPU time per start is reported beside the start rate, since a spin that wins wall time but burns processors slows a
parallel build; anything that pins or answers on the client's processor is tested with the lease at 1, 2 and 8
processors, idle and busy; the question about the lease kernel's idle polling goes to Manager first, with the exact
setting and its expected effect, as it would change every container lease.

## Options

### 1. A cheaper round trip

A round trip is a `sendmsg` on a Unix socket, the server waking on epoll, handing the call to a microthread of its
XNU emulation, and the answer coming back the same way: 28 µs, where a Linux socket ping-pong between two processes
on this machine is a few microseconds. Measure first where the 28 µs go (client side: the signal mask saved and
restored, `gettid`; server side: the wake-up, the hand-over to the microthread, the reply). Then, for the calls
that only look something up (`task_self_trap`, `thread_self_trap`, `host_self_trap`, `mach_reply_port`, `uidgid`,
`vchroot_path`), answer them on the thread that received them without the hand-over, if the measurement says the
hand-over is the cost.

- Gain: up to about 1 ms a start if the round trip halves; it helps every Mach call, not only starts.
- What can break: the server's locking (a call answered outside a microthread must not take locks that assume one).
- Fallback: a call that cannot be answered on the fast path goes the way it goes today; nothing changes for the
  client.

### 2. Fewer round trips at a start

**2a. A forked child that execs at once does not check in first.** Today the child of `fork` (and of
`posix_spawn`, which forks) checks in with the server, makes its thread's ports and sends five Mach messages before
it execs, after which all of it is thrown away and the new program checks in again: about 20 round trips, 0.5 ms.
Instead the child's check-in is deferred: the server learns of the child at the fork (from the parent, which it
already talks to) and registers it fully only when the child first makes a call that needs it, or at its exec.

- Gain: about 0.5 ms a start from a shell, make, Bazel's process wrapper or xcrun.
- What can break: anything that reaches the child between `fork` and `execve` by its pid (the parent's
  `task_for_pid`, `kill`, `proc_info`, the special ports `posix_spawn` installs around the fork). Each must make the
  server register the child on demand, as the check-in does now.
- Fallback: any Mach call in a deferred child, and any query about it, performs the full check-in first. A switch
  (`applehost-eager-checkin`) restores today's behaviour for a boot.

**2b. One start-up call after exec.** The new program asks the server for the same things every time (its task,
thread and host ports, a reply port, the vchroot path, the system configuration, its credentials, whether it starts
suspended or traced) and tells it the same things (dyld's image list, its path, its UUID, its code-signing
registration). One call that takes all of the latter and answers all of the former replaces about 15 to 20 round
trips.

- Gain: about 0.5 ms a start.
- What can break: the order the server relies on today (the image list before anyone may ask for it: #50; the
  stop for a suspended start after it: #52); port rights' reference counts (each answered port name must carry
  exactly the references the separate calls gave, or a later `mach_port_deallocate` destroys a right early).
- Fallback: a server without the call answers ENOSYS and the program makes the separate calls, as today. A test
  program compares the process's port names and their references after a start, old way against new.

Not proposed: keeping `task_self_trap` and `mach_reply_port` answers in the process. Each call gives the caller a
reference it may later release; answering from a cache would leave the counts wrong.

### 3. Starting from a process that is already initialised (not recommended now)

A resident applehost process with the shared cache mapped and its check-in done, which the server forks on a
`posix_spawn` and which then loads the requested program. It would skip mldr, applehost's start and most of the
check-in: perhaps 2 to 3 ms. But the new process would be the child of that resident process, not of whoever
spawned it, and Linux does not let a pid change parents: `waitpid`, `SIGCHLD`, process groups, sessions, the
controlling terminal, resource limits, credentials and `ptrace` would all have to be faked by the server for every
program, and any it missed would break programs in ways that are hard to see. It also cannot serve `fork` +
`execve`, which keeps its pid. I would come back to it only if 1 and 2 leave process start the dominant cost.

## Plan

1. Measure where a round trip's 28 µs go and where `fork`'s 1.2 ms go (no code change; a day).
2. Build 2a, then 2b, as separate PRs, each with the A/A and A/B start-rate method from #59, the port-reference
   test above, and the full regression including xcodebuild's UI test (which starts processes suspended).
3. Build 1 only if step 1 shows the hand-over is the cost. (It shows the cost is the move between processors: see
   "Step 1" above for what that changes.)

Together, if the estimates hold: a start from about 6.5 ms to about 4.5 ms, a third less, and builds a further
5–10% faster. That still leaves process start several times a Mac VM's; the next costs after that are the Linux
`fork` itself and the loading of applehost, which step 1's measurements will size.

## 2b, as built (2026-12-08): the small part only

Sorting a start's 58 round trips after exec by who makes them: about 16 are Darling's and juicebox's own
bookkeeping (the check-in, the root's path twice, code signing's state and registration, dyld's image list three
times, the program's path and UUID, the system's configuration, credentials, the start-suspended and tracer
questions), and about 42 are Apple's own Mach calls (task, thread and reply ports, port references, Mach messages),
which a combined call cannot take over without changing their reference counts. So a single start-up call could save
at most about 10 round trips, about 0.2 ms of a 7 ms start: **a ceiling of about 3%**. **It is not built** (Manager,
2026-12-08), and should not be proposed again unless round trips become far dearer than they are.

The part that needs no new call (the program taking from mldr the root's path and the system's configuration,
which mldr had already asked for) was built and measured, and is not kept either: it saved 2 round trips a start (78
to 76), and the start rate moved +0.9% against an A/A of −0.6%, nothing measurable, for two more members in the table
mldr and the emulation share (#62, its first version).
