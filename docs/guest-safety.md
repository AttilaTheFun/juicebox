# darlingserver: no guest call ends the server (2026-12-09)

A guest is any process of the container. darlingserver is the container's kernel: a call of a guest's that ends it
ends every process. Apple's crash reporter (docs/tracing.md, "Crash reports") reached such paths in a few boots, but
each of these is open to any guest. An audit of darlingserver (its own code and the XNU files it compiles) for paths
from a guest's call (an RPC, a MIG message on a port it holds, a thread or task it names) to a throw no one catches,
an assert, a hook meant for the server's own kernel threads, or the server's own memory:

| # | path | fixed |
|---|---|---|
| G1 | a call that throws: no catch on the way back to its microthread's top, so `std::terminate` | yes: its process is ended (SIGKILL) and said in the log (`patch-guest-safety.py`) |
| G1 | the main loop: a monitor's callback (a kqchan socket: a short message, an unknown number, a thread gone) or a thread's work that throws | yes: the monitor is dropped, or the thread's process ended |
| G2 | `thread_terminate` of a process's thread went to the kernel-threads-only hook, which threw | yes (#88): a thread ending itself waits in the call until its process ends (XNU's never returns); another process's is refused (`patch-crash.py`) |
| 1 | `task_for_pid(0)`, and `processor_set_tasks`, gave the kernel task: its map is the server's memory (reads, writes, `munmap`) | yes: never the kernel task |
| 2 | kqchan messages that throw on the main loop | yes, by G1 |
| 3 | `ptrace_thupdate` → a pending signal with no interrupt entered threw | yes: dropped |
| 4 | `sigprocess` outside an interrupt: `top()` of an empty stack | yes: EINVAL |
| 5 | `interrupt_exit` with no interrupt entered: `top()`/`pop()` of an empty stack; the thread's default state freed | yes: refused (`patch-guest-safety.py`), and the default state is never freed (#88) |
| 6 | `checkout` with an exec listener descriptor epoll refuses: `addMonitor` threw | by G1 (the process is ended) |
| 7 | `mach_vm_region` on a dead task's port: an ESRCH thrown through C code | yes: no region |
| 8 | the memory hooks catch only `system_error` | by G1 where they run in a call; not yet everywhere |
| 9 | a copy-in from a task whose size wraps its buffer's allocation | yes: KERN_INVALID_ARGUMENT |
| 10 | an interrupt entered while a call is queued: `doWork` threw | by G1 (the process is ended); a queue instead is next |
| 11 | an exception message to the kernel's handler for a thread in its crash report: a pending signal with no interrupt | yes, by 3 |
| 12 | the kernel's threads (through the kernel task): terminating or suspending one hangs the server | yes, by 1 |
| 13 | the thread suspension hook threw for a thread not current, or with interrupts off | not yet |
| 14 | the crash hold: its timer, an assert in exception delivery, a dying thread suspended or resumed | yes (#88) |

## mach_sq.c: the shared Mach queues

A task's region (its ports' queues, nodes, names and sets) is memory the task can write at any time, also while the
server reads it, so the server reads it as hostile. Audited (2026-12-10: `duct-tape/src/mach_sq.c` and `sq/mach-sq.c`,
which the server builds too, read end to end): no way found to an assert, a panic, a crash, the server's own memory,
another task's objects, or a wait on the task. What holds it:

- the region's geometry is the server's: both memory files are sealed against growing and shrinking, and the server's
  part (S) against the task's writes; a second attach is refused;
- every node index goes through `dsq_node()` (none past the end), every queue length is checked against the node count
  before a walk, so every walk has an end, and every retry loop is bounded (`SQ_ATTEMPTS`);
- a node is copied once and only that copy is looked at (kind, size, header); a token is honoured only from the
  server's part, an inline message only from the task's, and its header must match its port exactly;
- a token's message leaves the server's list when it is taken, so it can't be taken or freed twice; anything that
  doesn't add up poisons the region, and the task's ports leave the mode (their messages go on as XNU's own).

| # | path | fixed |
|---|---|---|
| S1 | the next set stamp went round again whenever the shared counter came to 0: the task's own stores to it could keep the server there, holding the region's lock | yes: 0 gives 1 (`patch-guest-safety.py`) |
| S2 | a receive on a set: up to 64 selections, each walking every member's queue (511 × 1280 nodes); a task can make each one a retry | yes: after 4 retries the set leaves the mode, as when it is empty |
| S3 | a queue length the task writes (up to 2^31) gives another task's sender "no buffer" or a timeout | no: only the task's own traffic, which it could refuse anyway |
| S4 | a task's region freed with a port still in the mode (logged) would leave the port pointing into it | no way found to get there; hardening (clear the slot's port, or keep the region) not done |
| S5 | the deepest path (a set leaving the mode: 512 members on the stack, then a queue's 1280 nodes) uses about 20 KB of a call's 64 KB stack | fits; estimated, not measured |

Not looked at: XNU's own callers (`ipc_pset.c`, `mach_port.c`) for lock order, and the mk_timer teardown behind S4.

G1 ends the guest whose call threw rather than answering it, because each call's reply has its own shape and one may
already have been sent. A throw that a guest can cause without misbehaving (7, a dead task under a debugger or the
crash reporter) is fixed where it happens, so that no innocent process is ended.
