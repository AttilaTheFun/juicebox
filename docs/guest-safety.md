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

Not audited yet: the shared Mach queue (`mach_sq.c`), a parser of memory the guest writes.

G1 ends the guest whose call threw rather than answering it, because each call's reply has its own shape and one may
already have been sent. A throw that a guest can cause without misbehaving (7, a dead task under a debugger or the
crash reporter) is fixed where it happens, so that no innocent process is ended.
