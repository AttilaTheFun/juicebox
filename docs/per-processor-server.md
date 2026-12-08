# Design: darlingserver answering on the caller's processor

Status: proposal, for review before darlingserver is changed (Manager, 2026-12-08). Follows docs/process-start.md
(#60).

## Why

darlingserver answers every call of every Apple process on one thread: its epoll loop runs each call itself (the
"inline" mode x86Sim added; upstream Darling's default is one worker thread). A call from a process on another
processor costs two cross-processor wake-ups. Measured on 2026-12-08 in a Nimbus lease (8 processors):

| | free (today) | the caller and the server held to one processor |
|---|---|---|
| a round trip (pair of calls) | 43–48 µs | 8–11 µs |
| starts of `/usr/bin/true`, one loop of fresh shells | baseline | **+55%**, and 27–29% less processor time a start |

That is the largest single gain found for process start. Linux's scheduler will not bring the two together on its
own: when a client wakes the server and sleeps, it places the server on an idle processor rather than the waker's
(the lease's processors share their caches, so this is not a topology problem, and the scheduler's features cannot
be changed from inside a container).

The server is also becoming a bottleneck: with several start loops at once it used 23% of a processor for one loop,
59% for four, 78% for eight, and eight loops started only 2.9 times as many processes as one.

## The cheaper middle steps, and why they do not do it

Both keep one server thread. Measured with 1, 4 and 8 start loops running at once (starts a second, all loops
together, against everything free):

| loops at once | everything on the server's processor | the server alone held to one processor |
|---|---|---|
| 1 | **+55%** | −0.4% |
| 4 | −55% | −1.7% |
| 8 | −67% | −12% |

- **Clients moving to the server's processor** for their calls is the first column: it wins only while a single
  process is making calls. A build starts many at once, and they then queue on one processor. Moving for each call
  separately would also cost two `sched_setaffinity` calls and a migration a call, and the server, still on one
  processor, would serve every client from there.
- **The server moving to each caller's processor** gives the one-caller case at best; with several callers the server
  migrates at every call, which is the cost it is meant to avoid. The second column shows what holding the server
  still does without bringing clients to it: nothing, or worse. It also cannot learn a caller's processor without a
  change to the call's header.

So the gain for a parallel build needs a server thread on each processor, each answering the processes that run
there.

## The design

1. **One worker thread per processor the container may use** (the count #54 settled), each held to its processor,
   with its own epoll loop and its own socket (`.darlingserver.sock.<n>`), running calls inline as today's single
   thread does. The existing socket stays, served by any worker.
2. **A client sends each call to the socket of the processor it is on.** The emulation already reads the current
   processor cheaply from the thread's rseq area (patch-kernel.py, `getcpu`). The answer comes back on the client's
   own socket, as today, from whichever worker answered.
3. **Shared state.** Upstream darlingserver has a multi-worker mode (`DSERVER_SINGLE_THREADED=OFF`: as many workers
   as processors), and its XNU emulation's locks (`duct-tape/src/locks.c`: microthread mutexes over native queue
   locks) were written for it. What has not run with several workers is what x86Sim and juicebox added since: the
   inline mode, the outbox, kqchan, IOSurfaces, memory entries, the process registry's changes, code signing, the
   processor-count and timebase changes. Each needs reading for state touched without a lock.

## Plan

A. **Measure upstream's multi-worker mode as it is**: one socket and N workers (a build option, no new code), with
   the start-rate method at 1, 4 and 8 loops and the full regression. It answers two questions before anything is
   written: is the server safe with several workers today, and how much of the gain do several workers give alone
   (the bottleneck), without the per-processor sockets (the wake-ups)?
B. **Audit** x86Sim's and juicebox's additions to the server for shared state, and build darlingserver once with
   ThreadSanitizer (it is a Linux program) to run the regression under it.
C. **Per-processor sockets and pinned workers** (1 and 2 above), as a PR, if A and B say the server can be made safe.

**Fallback.** A boot switch keeps today's single inline thread; a client whose processor has no socket of its own
(a server without the feature, or a processor added since it started) sends to the existing socket.

**What can break.** Races in state nobody locked because nobody had to (B is for those); deadlocks between the
emulation's locks and the server's own; the order of a thread's calls and its server-to-client calls (they stay on
the thread's own socket, but may be sent by different workers); fairness when one processor's worker is busy.
Tests, beyond the full regression and the A/A + A/B start rate at 1, 4 and 8 loops: the thread churn tests, a start
storm (eight loops for ten minutes), the port reference test from docs/process-start.md, and the regression under
ThreadSanitizer.

**Expected.** About +50% for a process start made alone (measured above); for parallel starts, more than today's
2.9 times at eight loops, by how much step A measures. Step A is a day; B a few days; C a week, depending on B.

## Step A: upstream's multi-worker mode, as it is (2026-12-08)

darlingserver built with `DSERVER_SINGLE_THREADED=OFF` (no other change: six threads, the epoll thread and five
workers) does not boot the container. Within seconds of the boot's start it stops answering: three Apple processes
are up, launchd among them, and the server uses no processor time. Its threads (gdb):

- one worker waits for the read side of a process's `_rwlock` (`Process::vchrootPath`, answering a `vchroot_path`
  call);
- the write side is held by another worker, which is idle, parked in the work queue waiting for work.

So a microthread took a process's native lock (`std::shared_mutex`, a pthread rwlock), was suspended while holding
it, and its worker went on to other work; the lock stays held until that microthread runs again, and the call that
would let it run is the one waiting for the lock. With one thread this never shows: every microthread runs on the
same thread, and the next one to want the lock finds it already held by its own thread. A candidate for the holder is
`Process::notifyCheckin` (every process's first call), which keeps the write lock across the XNU emulation's task and
thread creation, where a microthread can wait on the emulation's own locks.

What this means for the plan: there is no measurement of several workers to be had before B. Upstream's mode
deadlocks at the first process; making several workers safe starts with B, and its first item is the rule this
breaks: **no native lock may be held across anything that can suspend a microthread.** B's audit lists every native
lock in the server and every path that holds one across such a call.

## Step B, first part: native locks held where a microthread can suspend (2026-12-08)

A lease-only build of today's single-threaded darlingserver counted, per microthread, the native locks (pthread
mutexes and rwlocks, wrapped at link time) its own code held, and logged a backtrace, once for each distinct stack,
whenever a microthread with any held made a call that can suspend it: taking an emulation mutex, waiting on an
emulation semaphore or condition variable, or `Thread::suspend` itself. (With one thread these rarely suspend for
real, which is why nothing shows; with several workers, any one of them can deadlock as step A did.)

Over a boot and the full regression (the thread tests, the three simulator screens, Visor's clean build, the
`xcodebuild` UI test; all passed with this server): **429 distinct stacks, all from one function, `Process::notifyCheckin`** (first grouped as two; the full stacks put the second inside the first).

| where the native lock is held | stacks | what it calls with the lock held |
|---|---|---|
| `Process::notifyCheckin`, the process's `_rwlock` for writing (every process's first call) | 421 | the emulation's task and thread destruction at an exec (`dtape_task_destroy` 217, `dtape_thread_destroy` 52, `dtape_semaphore_destroy` 60, `ipc_importance_disconnect_task` 8) and creation (`dtape_task_create` 56, `dtape_semaphore_create` 20, `dtape_thread_create` 8, `dtape_semaphore_up` 8) |
| (also `notifyCheckin`: first read as x86Sim's kqueue channel, `Kqchan::MachPort::_notify`, but reached from the old task's IPC teardown in `dtape_task_destroy`) | 8 | `Thread::kernelAsync` → `dtape_semaphore_up` |

The first is step A's deadlock. Both can be fixed by doing the emulation's work outside the native lock: in
`notifyCheckin`, take what has to be destroyed out of the process under the lock and destroy it after, and create the
new task and thread before taking the lock to install them; in `_notify`, decide under the mutex and signal after
releasing it. Both are needed with one thread too only for clarity, not for correctness, so their regression is the
proof they change nothing there.

This covers the paths the regression runs, not every path. Still to do in B: ThreadSanitizer. darlingserver switches
microthreads with `getcontext`/`setcontext`, which ThreadSanitizer only follows if each switch is announced to it
(`__tsan_create_fiber`, `__tsan_switch_to_fiber`); without that it reports nonsense. So the TSan build needs those
annotations in the microthread switch first.

## Step B (i) and (ii), 2026-12-08

**(i)** #63: `notifyCheckin` does the emulation's work without the process's lock (exec) and without the parent's
(fork), and the check stays as a debug build (`-DJUICEBOX_LOCKCHECK=ON`). The full regression under the check build
logs nothing; the plain build passes it too.

**(ii)** Upstream's multi-worker mode on top of (i), with the check: it no longer deadlocks on a held lock, and the
check logs nothing; but the boot still stops, about 50 s in, at 58 processes. 55 of them wait in `recvmsg` for the
server's answer, and the server is idle: its epoll thread waits for messages and its workers for work. So answers
are lost, or microthreads are suspended with nothing left to resume them: a wake-up lost between workers, which is
the kind of race (iii), ThreadSanitizer, is for. No measurement of several workers is possible before that is found.

## Step B (iii): ThreadSanitizer, and what stops the multi-worker boot (2026-12-08)

The TSan build is `darlingserver/tsan.py` (branch `tsan-option`): `-DJUICEBOX_TSAN=ON`, off by default, compiled out
otherwise. Each microthread is a TSan fiber, and each of the ten `setcontext` switches in `thread.cpp` is announced
(`__tsan_switch_to_fiber`). libsimple is instrumented too: its locks are what orders the emulation's mutexes, and
without them every access under those reads as a race. (My first TSan runs missed that, and printed about 3,700
reports a minute, almost all false; also, the reports go to the boot's log on stderr, not to `TSAN_OPTIONS`' path.)

**Races TSan reports** in a multi-worker boot, once libsimple is instrumented: 35 distinct, about 1,600 reports in two minutes. None of them
explains the stall. The most frequent:

| reports | where | reading |
|---|---|---|
| 891 | `dtape_mutex_assert` reads the owner without the queue lock, against `dtape_mutex_unlock` | benign: it only compares the owner with the caller |
| 436 | `ipc_kobject_server`: `kernel_task->messages_received++` / `messages_sent++` | statistics counters, benign |
| 155 | `io_reference` / `io_release`: a plain read of `io_references` beside the CAS | XNU's own pattern, benign |
| 11 | `task_set_info` (the audit token, written under the task lock) against an unlocked `memcpy` of it | a torn audit token can be read; to fix before more workers |
| 5 | psynch's `hashinit` against `_pth_proc_hashdelete` | per-process table set up and torn down at once; to fix |
| rest | waitq/ltable free lists, mpsc queue, `x86sim_rpcstats` counters | to go through one by one |

**What stops the boot is not a data race but a lost wakeup in impersonation.** With gdb on a stalled server (work
queue and outbox empty, both workers waiting for work): launchd's second thread (ns 2) is marked running and
deferred, which only `Thread::impersonate()` does, and no worker runs it. Kqchan's handlers (`MachPort::_modify`,
the read, `_notify`) run as kernel microthreads that impersonate the thread a request is for, then call the
emulation (`dtape_kqchan_mach_port_fill` / `_modify`), which can wait. The wait is made as the impersonated thread's
duct-taped thread: the suspend hook sends it to the impersonator (`dtape_hook_thread_suspend`), but the wakeup comes
to the impersonated thread (`dtape_hook_thread_resume` → `Thread::resume`), which isn't suspended, so it does
nothing, and the impersonator never runs again. launchd's Mach port events stop, and every program waiting on
launchd with them. With one worker such a wait almost never happens; with two it does at once.

Sending that wakeup to the impersonator instead (tried, two ways) does not work: the impersonated thread can be in a
wait of its own (launchd's thread receiving in `mach_msg`) while it is impersonated, and one duct-taped thread holds
one wait. The server panicked (`semaphore_block`, then `thread already waiting`). So the multi-worker server needs a
decision on impersonation before anything else:

1. Kqchan's work runs on the thread itself (a pending call or continuation of that thread), as XNU does its kevent
   processing, instead of on a kernel microthread impersonating it. Closest to XNU; a waiting thread then has to be
   interrupted to do it.
2. The impersonator waits as itself: impersonation lends the task and the identity (`current_task`, ports) but not the
   thread a wait is made on. Needs a look at which of the emulation's paths read `current_thread()` for more than
   waiting (`ipc_mqueue` receive's `ith_*` fields do).
3. Impersonation is kept, and all of it runs on one worker (an impersonation worker), so waits made while
   impersonating keep today's single-threaded behaviour. Least change; it serializes Kqchan's work.

Until one is chosen, the multi-worker server can't boot, and C's measurement can't start. The single-threaded server
is unaffected (the regression of #63 is the proof); the TSan option itself changes nothing unless it is turned on.

## Reading a TSan run (2026-12-08)

How to run it: `cmake -DJUICEBOX_TSAN=ON -DDSERVER_SINGLE_THREADED=OFF` in the build directory, `ninja darlingserver`,
install that server and boot as usual (`tools/harness/boot-run.sh`). Things to know before reading the output:

- The reports go to the boot's log (`/tmp/macos-boot.*`, darlingserver's stderr), not to `TSAN_OPTIONS`' `log_path`.
- A run can only be read until about 200 microthreads are alive. After that TSan's own runtime stops: each fiber
  holds one of its fixed set of thread slots (256, as far as I know), and its global reset waits for fibers that are
  parked and never run. Every worker then waits in `__tsan::SlotLock`. That is TSan, not the server.
- A duct-tape `panic()` prints its stack in this build.

**Known benign** (they stay; ignore them when reading a run). Counts are from one boot of the multi-worker server
with #68's fixes:

| reports | where | why it's benign |
|---|---|---|
| 1765 | `dtape_mutex_assert` (locks.c) reads `dtape_owner` without the queue lock, against `dtape_mutex_lock` / `_unlock` | it only compares the owner with the caller, which no other thread can make equal |
| 817 | `ipc_kobject_server`: `kernel_task->messages_received++`, `messages_sent++` (and `ipc_kmsg_send`'s) | statistics counters, read by nothing that depends on them |
| 212 | `io_reference` / `io_release`: a plain read of `io_references` beside `OSCompareAndSwap` | XNU's own pattern: the CAS decides, the plain read only feeds its first try and a sanity check |
| ~15 | `x86sim_rpcstats_tick`, `x86sim_mstat_us` against the calls they count | our own statistics |
| 1 | "unlock of an unlocked mutex" on a `pthread_rwlock_t` that a microthread's fiber unlocks after its worker's fiber locked it (the world lock of the impersonation-alone branch, if it is in) | TSan counts lock owners per fiber; glibc's rwlock counts them per OS thread, which is the same |

**Fixed** (#68): a task's audit token copied torn (`task_set_info` against `task_info` and the trailers); psynch's
shared hash mask rewritten by every process (`hashinit` against `_pth_proc_hashdelete`).

**Not yet classified** (neither fixed nor known benign; to go through before more workers are trusted): the waitq
and ltable free lists (`ltable_alloc_elem` / `_free_elem`, `wql_ensure_free_space`, `lt_elem_idx`),
`waitq_assert_wait64_locked` against `waitq_irq_safe` and `waitq_wakeup64_thread`, `__mpsc_queue_append_update_prev`
against `free`, `ipc_mqueue_post` against itself, `ipc_kmsg_send` and `dtape_sq_mqueue_send`,
`ipc_mqueue_select_on_thread` against `sq_receive_node`, `ipc_object_validate` / `filt_machportdetach` against
`ipc_port_clear_receiver` and `ipc_port_destroy`, `ipc_kobject_set_atomically`, `ipc_entry_grow_table` against
`ipc_right_delta`, `ipc_port_impcount_delta` against `ipc_port_send_update_inheritor`, `thread_start` against
`waitq_assert_wait64_locked`, and `pthread_cond_broadcast` against `pthread_cond_destroy`. Most are XNU structures
that XNU guards with spinlocks and interrupt masking, which the emulation maps onto its own mutexes; each needs
checking that the mapping really orders it.

## Option 2: the audit before any code (2026-12-08)

Option 2 (Manager's decision): while a microthread impersonates another thread, it lends that thread's *task* (its
identity: address space, IPC space, audit token), and every wait belongs to the microthread that really runs. Today
impersonation swaps the whole thread: `dtape_hook_current_thread` returns the impersonated thread's duct-taped
thread, so the impersonator's waits are made as that thread, and their wakeups go to it (step B (iii)).

**Where impersonation happens.** Only in `Kqchan::MachPort`: `_modify` (`dtape_kqchan_mach_port_modify`), the read
(`dtape_kqchan_mach_port_fill`, `_has_events`) and `_notify`'s `_processInline` (`_fill`). From there the emulation
reaches `filt_machportprocess`, `mach_msg_receive_results`, `ipc_kmsg_copyout*`, `ipc_mqueue_*`, the right and
object code they call, the trailers, and copyout into the client's memory.

**How the emulation finds the current task.** In this XNU, `current_task()` is `current_thread()->task`,
`current_map()` is `current_thread()->map`, and `current_space()` is `current_task()->itk_space`
(`kern/task.h`, `vm/vm_map.h`, `ipc/ipc_space.h`). So option 2 is:

1. `current_thread()` returns the running microthread's own duct-taped thread (the impersonator's, a kernel
   thread's), always.
2. `current_task()`, `current_map()` and `current_space()` stop going through the thread: they become the task
   being impersonated, if there is one (the server already has `dtape_hook_current_task`, which knows), and
   otherwise the thread's.
3. Every place that reaches the task through a thread variable holding `current_thread()` changes to
   `current_task()` / `current_map()`, and every place that keeps state on "the current thread" that has to
   outlive one run is decided: the impersonator's, or the impersonated thread's.

**The sites** (all of the compiled duct-tape: 140 `current_thread()` calls in 31 files, 206 reads of a field through
it; found with `/root/ct-audit.py` and `/root/dt-audit.py` on the lease, both short scans):

*A. Identity reached through the thread: change to the task (about 20 sites).*
- the trailers: `ipc_kmsg.c:2052-2053`, `mach_msg.c:323-324`, `ipc_mig.c:707-708` (`->task->sec_token`, the
  audit token);
- `memory.c:2745`: `vm_map_copy_overwrite(current_thread()->map, …)`, the copyout into the client's memory;
- `mach_port.c:2514` (`t->task->task_exc_guard`), `ipc_tt.c:1252` (`thread->task`), `exception.c:582-585`
  (`thread->task->map`, a debug check and its message), `task.c:1586-1587` (`task_findtid`: `self->thread_id`,
  `self->task`, an assert);
- `ipc_port.c:1764-1802` (`self->thread_group`), `thread_call.c:1743-1745` (`self->t_ledger`): accounting of the
  thread itself; on the impersonator they're right as they are (kernel thread groups and ledgers).

*B. Per-wait and per-receive state: the running microthread's, which option 2 makes them (no change).*
- XNU's receive scratch on the thread: `ith_state` (18 reads), `ith_knote` (9), `ith_receiver_name`,
  `ith_continuation`, `ith_option`, `ith_msg_addr`, `ith_rpc_reply`, `ith_msize`, `ith_kmsg`, `ith_object`,
  `ith_rsize`, `ith_seqno`, `ith_assertions`, `ith_messages`, `ith_ppriority`, `ith_qos_override` (about 100
  reads). Each receive runs from start to end in one microthread, so whichever thread it is, it's the same one
  throughout.
- semaphore waits (`sth_*`), turnstiles and inheritors (`turnstile`, `inheritor`, `inheritor_flags`,
  `handoff_thread`, `options`), `wait_result`, `rwlock_count`, `sched_flags`, `base_pri`, `active`, `inspection`,
  `ast`: the waiter's state.
- the duct-tape's own: `thread_block_parameter` (`block_suspend_gate`, `wakeup_pending`, `context`), the mutex and
  condition variable queues (`locks.c`, `condvar.c`: `mutex_link`, `context`), `waitq_held` (`misc.c`).

*C. State that outlives a run: decided one by one.*
- `dtape_thread_reserve_region` / `_take_reserved_region` (`memory.c:990`, `1030`): user memory reserved "by an
  earlier attempt to receive the same message", kept on the thread so that a retried receive finds it. Kqchan's
  handlers run on a pool of kernel threads (`kernelAsync`), so a retry may run on another one: these must stay
  with the impersonated thread (looked up through it, not through `current_thread()`).
- `kqchan.c:85` (`dtape_kqchan_mach_port_fill`): sets the thread's `kevent_ctx` (the buffer for the event) and
  `filt_machportprocess` reads it back in the same call. Same run, so the impersonator's is right, but both ends
  have to use the same thread; they will, through `current_thread()`.
- `mach_msg_receive_results` (`mach_msg.c:404`, `481`): `receive_restart_allowed` and `pending_receive_*`, a
  message held for a restarted receive. Only a client's own restartable `mach_msg` sets these up; Kqchan's fill
  doesn't, so on the impersonator they stay unused.
- `mach_sq.c:1498` (`sq_local_wait`), `psynch.c` (`current_uthread`, `_sleep_continue`, `shim_current_map`,
  `shim_psynch_wait_prepare`, `shim___pthread_testcancel`), `thread.c` (`load/save_state`, `act_get/set_state`,
  `thread_info`, `thread_set_mach_voucher`, `thread_wire`, `thread_suspend`, `thread_terminate_self`,
  `wait_while_user_suspended`): a client thread's own calls, never reached while impersonating. Nothing changes;
  an assert that no microthread is impersonating there would catch a mistake.
- `ith_special_reply_port` (`mach_msg.c:846`, `ipc_tt.c:1314-1351`, `mach_debug.c:743-752`) and
  `ith_voucher`/`ith_voucher_name` (`ipc_kmsg.c:2319`): thread-bound in XNU (a thread's special reply port, its
  voucher). Reached from a client's send and from `thread_get_special_reply_port`, not from Kqchan's receive; same
  assert.

**Size.** Code: the hook change (1), the three macros (1 header), about 12 identity sites in A, the reserved-region
lookup in C, and asserts for C's client-only paths; about half a day. Then the multi-worker boot, the regression on
both servers, and TSan: about half a day if nothing new turns up. So about a day, at the time box. The risk is in what
a scan can't see: state XNU keeps on the thread across calls through a path I haven't read. The boot is the test of
that; if it still stalls after these changes, I stop there and report, as agreed.

### Option 2, the result (2026-12-08, same day)

Done as the audit says (`darlingserver/option2.py`, branch `option2-impl`, not applied by install.sh): the current
thread is the running microthread, `current_task()` / `current_map()` follow the impersonated thread
(`juicebox_identity_thread()`), the trailers, the copyout map and the port-guard check use the task, and reserved
receive memory stays with the impersonated thread. With the TSan option off it compiles without changes elsewhere.

- **Single-threaded server:** unchanged behaviour. The screens match main's against the Mac VM's references:
  home 87.4%, Settings 100.0%, Safari 100.0% within 2 (main: 87.3 / 100.0 / 100.0).
- **Multi-worker server:** the impersonation stall is gone (with TSan the boot passed 90 processes and kept going,
  where it used to stop at 58-85). The plain build now **panics** early in the boot, in a client thread's own call,
  not near impersonation. Caught with gdb, two forms:
  - `semaphore_block`, in a client's `semaphore_timedwait`: the thread (ns 283, not impersonated) blocks with
    `TH_WAIT` already clear but still on the semaphore's wait queue, with `wait_result` still `THREAD_WAITING`.
  - "thread already waiting", in a client's `mach_msg` receive: a new wait is asserted on a thread still on a wait
    queue.

  Both are a thread's wait state left half-updated. Its duct-taped thread looks as if a wakeup from one wait landed in
  the next, or as if a path cleared the wait flag without setting a result. `thread_lock` is a real (emulated) mutex,
  so this isn't an obviously missing lock. It is a new multi-worker race in the wait/wakeup state, under the
  impersonation one, and finding it is a new investigation.

Per the agreed time box, I stopped here. Option 2 is sound for impersonation and harmless with one worker. The
multi-worker server has at least one more race in thread wait state before it can boot, and I can't say how many
after that.
