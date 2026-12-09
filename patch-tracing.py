#!/usr/bin/env python3
# Darling's side of debugging in the container: what lldb (debugserver) and a PT_TRACE_ME tracer need of the kernel,
# as XNU has it. Each change says what failed without it; tools/calls/ptrace.c, cancel-msg.c and dyldinfo.c and
# tools/calls/lldb-check.sh check them (their Mac answers in their headers). applehost.c has its own side (the
# registers of a thread stopped in a call, user_state_hook; the image list dyld tells, PROC_INFO_CALL_SET_DYLD_IMAGES).
# Run by install.sh after its own changes (patch-kernel.py's interface table and signal handler wrap, which it extends;
# darlingserver's real_ids, after which its call goes), on the same checkout:
#   patch-tracing.py <darling checkout>
import sys

D = sys.argv[1]
EMU = D + "/src/external/xnu/darling/src/libsystem_kernel/emulation"
SERVER = D + "/src/external/darlingserver"
root = EMU


def edit(rel, old, new, count=1):
    p = root + "/" + rel
    s = open(p).read()
    if new in s:
        return
    if s.count(old) != count:
        sys.exit(f"patch-tracing.py: {p}: expected {count} of {old[:60]!r}, found {s.count(old)}")
    open(p, "w").write(s.replace(old, new))


# ---- PT_ATTACHEXC's stop as a Mach exception
# The stop a debugger's PT_ATTACHEXC sends is reported as a Mach exception (EXC_SOFTWARE/EXC_SOFT_SIGNAL, SIGSTOP), as
# XNU does: a real SIGSTOP stops a Linux process without running any handler, so darlingserver never heard of it and
# debugserver waited for it in vain (30 s, then "Attach failed").
edit("include/linux_premigration/signal/sigexc.h",
     "#define SIGNAL_S2C (LINUX_SIGRTMIN + 1)\n",
     "#define SIGNAL_S2C (LINUX_SIGRTMIN + 1)\n"
     "// A tracer's stop (PT_ATTACHEXC): Linux's SIGSTOP stops a process without running a handler, so a debugger sends\n"
     "// this instead, and sigexc_handler takes it as a SIGSTOP sent by a process: darlingserver reports it to the\n"
     "// debugger as a Mach exception (EXC_SOFT_SIGNAL) while the process is traced, and stops the process otherwise.\n"
     "#define SIGNAL_SIGEXC_STOP (LINUX_SIGRTMIN + 2)\n")

c = "src/linux_premigration/signal/sigexc.c"
edit(c,
     "void sigexc_setup1(void)\n{\n\thandle_rt_signal(SIGNAL_SIGEXC_SUSPEND);\n\thandle_rt_signal(SIGNAL_S2C);\n}\n",
     "static void install_sigexc_handler(int linux_signum, bool restart, bool onstack);\n\n"
     "void sigexc_setup1(void)\n{\n\thandle_rt_signal(SIGNAL_SIGEXC_SUSPEND);\n\thandle_rt_signal(SIGNAL_S2C);\n"
     "\tinstall_sigexc_handler(SIGNAL_SIGEXC_STOP, true, true);\n}\n")
edit(c,
     "\tset |= (1ull << (SIGNAL_S2C-1));\n",
     "\tset |= (1ull << (SIGNAL_S2C-1));\n\tset |= (1ull << (SIGNAL_SIGEXC_STOP-1));\n")
edit(c,
     "\tif (linux_signum == LINUX_SIGCONT)\n\t\tgoto out;\n",
     "\tif (linux_signum == LINUX_SIGCONT)\n\t\tgoto out;\n\n"
     "\t// a tracer's stop (see SIGNAL_SIGEXC_STOP) is a SIGSTOP that a process sent\n"
     "\tbool tracer_stop = linux_signum == SIGNAL_SIGEXC_STOP;\n"
     "\tif (tracer_stop)\n\t\tlinux_signum = LINUX_SIGSTOP;\n")
edit(c,
     "\tint sig_code = info ? info->si_code : 0;\n",
     "\tint sig_code = info ? info->si_code : 0;\n"
     "\tif (tracer_stop)\n\t\tsig_code = 0; // SI_USER, not the SI_QUEUE it came with\n")

p = "src/xnu_syscall/bsd/impl/misc/ptrace.c"
edit(p,
     "long ptrace_wait_tracee(int pid, int* linux_status, int nohang)\n",
     "// Whether a process has a handler for a Linux signal (SigCgt in /proc/<pid>/status), which every program of\n"
     "// Darling's has for SIGNAL_SIGEXC_STOP once it has started; until then the signal would end it.\n"
     "static bool catches_signal(int pid, int linux_signum)\n{\n"
     "\tchar path[32] = \"/proc/\";\n\tint len = 6;\n\tchar digits[12];\n\tint nd = 0;\n"
     "\tfor (unsigned v = (unsigned) pid; v != 0; v /= 10)\n\t\tdigits[nd++] = '0' + (v % 10);\n"
     "\twhile (nd > 0)\n\t\tpath[len++] = digits[--nd];\n"
     "\tconst char suffix[] = \"/status\";\n\tfor (int i = 0; i < (int) sizeof(suffix); i++)\n\t\tpath[len++] = suffix[i];\n\n"
     "\tint fd = sys_open_nocancel(path, BSD_O_RDONLY, 0);\n\tif (fd < 0)\n\t\treturn false;\n"
     "\tchar buf[2048];\n\tint n = sys_read_nocancel(fd, buf, sizeof(buf) - 1);\n\tclose_internal(fd);\n"
     "\tif (n <= 0)\n\t\treturn false;\n\tbuf[n] = '\\0';\n\n"
     "\tconst char key[] = \"\\nSigCgt:\";\n"
     "\tfor (char* p = buf; *p != '\\0'; p++)\n\t{\n"
     "\t\tint k = 0;\n\t\twhile (key[k] != '\\0' && p[k] == key[k])\n\t\t\tk++;\n"
     "\t\tif (key[k] != '\\0')\n\t\t\tcontinue;\n"
     "\t\tp += k;\n\t\twhile (*p == ' ' || *p == '\\t')\n\t\t\tp++;\n"
     "\t\tunsigned long long mask = 0;\n"
     "\t\tfor (;; p++)\n\t\t{\n"
     "\t\t\tif (*p >= '0' && *p <= '9')\n\t\t\t\tmask = (mask << 4) | (unsigned) (*p - '0');\n"
     "\t\t\telse if (*p >= 'a' && *p <= 'f')\n\t\t\t\tmask = (mask << 4) | (unsigned) (*p - 'a' + 10);\n"
     "\t\t\telse\n\t\t\t\tbreak;\n\t\t}\n"
     "\t\treturn (mask >> (linux_signum - 1)) & 1;\n\t}\n\treturn false;\n}\n\n"
     "// A process's state letter (the third field of /proc/<pid>/stat: T when stopped), or 0\n"
     "static char proc_state(int pid)\n{\n"
     "\tchar path[32] = \"/proc/\";\n\tint len = 6;\n\tchar digits[12];\n\tint nd = 0;\n"
     "\tfor (unsigned v = (unsigned) pid; v != 0; v /= 10)\n\t\tdigits[nd++] = '0' + (v % 10);\n"
     "\twhile (nd > 0)\n\t\tpath[len++] = digits[--nd];\n"
     "\tconst char suffix[] = \"/stat\";\n\tfor (int i = 0; i < (int) sizeof(suffix); i++)\n\t\tpath[len++] = suffix[i];\n\n"
     "\tint fd = sys_open_nocancel(path, BSD_O_RDONLY, 0);\n\tif (fd < 0)\n\t\treturn 0;\n"
     "\tchar buf[512];\n\tint n = sys_read_nocancel(fd, buf, sizeof(buf) - 1);\n\tclose_internal(fd);\n"
     "\tif (n <= 0)\n\t\treturn 0;\n\tbuf[n] = '\\0';\n"
     "\t// the command name may contain anything, so look after the last ')'\n"
     "\tchar* p = buf + n;\n\twhile (p > buf && *p != ')')\n\t\tp--;\n"
     "\treturn (*p == ')' && p[1] == ' ') ? p[2] : 0;\n}\n\n"
     "long ptrace_wait_tracee(int pid, int* linux_status, int nohang)\n")
edit(p,
     "\t\t\ttracee_add(pid);\n\t\t\tsys_kill(pid, SIGSTOP, 1);\n\n"
     "\t\t\tret = dserver_rpc_ptrace_sigexc(pid, true);\n"
     "\t\t\tif (ret < 0) {\n\t\t\t\t__simple_printf(\"dserver_rpc_ptrace_sigexc failed internally: %d\", ret);\n"
     "\t\t\t\t__simple_abort();\n\t\t\t}\n\t\t\tret = errno_linux_to_bsd(-ret);\n",
     "\t\t\ttracee_add(pid);\n\n"
     "\t\t\t// signals become Mach exceptions first, so that the stop below reaches the debugger as one\n"
     "\t\t\tret = dserver_rpc_ptrace_sigexc(pid, true);\n"
     "\t\t\tif (ret < 0) {\n\t\t\t\t__simple_printf(\"dserver_rpc_ptrace_sigexc failed internally: %d\", ret);\n"
     "\t\t\t\t__simple_abort();\n\t\t\t}\n\t\t\tret = errno_linux_to_bsd(-ret);\n\n"
     "\t\t\t// the stop XNU sends with PT_ATTACHEXC; a real SIGSTOP would stop the process without telling anyone\n"
     "\t\t\tif (catches_signal(pid, SIGNAL_SIGEXC_STOP))\n\t\t\t{\n"
     "\t\t\t\tLINUX_SYSCALL(__NR_kill, pid, SIGNAL_SIGEXC_STOP);\n"
     "\t\t\t\t// a process that was spawned suspended (or stopped) waits in a real Linux stop, where it would never\n"
     "\t\t\t\t// take the signal: let it go on, and the kernel runs the signal's handler before any of its own code,\n"
     "\t\t\t\t// which holds it there as the debugger's stop\n"
     "\t\t\t\tif (proc_state(pid) == 'T')\n\t\t\t\t\tsys_kill(pid, SIGCONT, 1);\n"
     "\t\t\t}\n"
     "\t\t\telse\n\t\t\t\tsys_kill(pid, SIGSTOP, 1);\n")
# A breakpoint's exception names where it is: on arm64 XNU reports a brk as EXC_BREAKPOINT (EXC_ARM_BREAKPOINT, its PC),
# and lldb takes a subcode of 0 for a single step, so it reported its own breakpoints (dyld's image notifier first) as
# stops it did not expect. Linux's si_addr for a brk is not to be relied on: the PC of the frame is.
edit(c,
     "\tunsigned long long sig_addr = info ? (unsigned long long) info->si_addr : 0;\n",
     "\tunsigned long long sig_addr = info ? (unsigned long long) info->si_addr : 0;\n"
     "#if defined(__aarch64__) || defined(__arm64__)\n"
     "\t// a breakpoint's exception names its PC (XNU: EXC_ARM_BREAKPOINT); a single step (TRAP_TRACE) and a hardware\n"
     "\t// breakpoint (TRAP_HWBKPT) name none\n"
     "\tif (linux_signum == LINUX_SIGTRAP && ctxt != NULL)\n"
     "\t\tsig_addr = (sig_code == 2 || sig_code == 4) ? 0 : (unsigned long long) ctxt->uc_mcontext.gregs.pc;\n"
     "#endif\n")

# pthread_cancel of a thread waiting in mach_msg: XNU's __pthread_markcancel aborts the wait (thread_abort_safely),
# the trap returns MACH_RCV_INTERRUPTED, and Apple's mach_msg() (which strips MACH_RCV_INTERRUPT before the trap)
# gives that to a caller that asked for it and receives again for one that did not; the thread acts on the cancel at
# its next pthread_testcancel(). A receive through the shared queue waits on a futex in the thread, out of the
# server's reach, so it waited on, and debugserver's detach, which cancels and joins its exception thread (a
# pthread_testcancel() and a mach_msg(MACH_RCV_INTERRUPT) in a loop), hung: lldb said "Detach failed". Such a wait is
# an abortable one now: each mark ends one, as thread_abort_safely() does, and a receive that comes after waits.
h = "include/xnu_syscall/bsd/impl/bsdthread/pthread_canceled.h"
edit(h,
     "#define PTHREAD_CANCEL_DISABLED_BYTE 2\n",
     "#define PTHREAD_CANCEL_DISABLED_BYTE 2\n"
     "// The thread sets its fourth byte when a mark has ended an abortable wait (pthread_abortable_syscall()).\n"
     "#define PTHREAD_CANCEL_ABORTED_BYTE  3\n")
edit(h,
     "long pthread_cancelable_syscall_restart(long a1, long a2, long a3, long a4, long a5, long a6, int nr);\n",
     "long pthread_cancelable_syscall_restart(long a1, long a2, long a3, long a4, long a5, long a6, int nr);\n\n"
     "// makes a Linux syscall that blocks in a wait XNU's thread_abort_safely() ends (a mach_msg receive): the thread's\n"
     "// mark for cancellation ends one such wait, whether it comes before or while the syscall blocks, as\n"
     "// PTHREAD_SYSCALL_ABORTED; the waits after it block, as in XNU, until the thread acts on the cancel. Otherwise the\n"
     "// syscall's own result (-LINUX_EINTR for any other signal)\n"
     "#define PTHREAD_SYSCALL_ABORTED (-0x7fff)\n"
     "long pthread_abortable_syscall(long a1, long a2, long a3, long a4, long a5, long a6, int nr);\n")
pc = "src/xnu_syscall/bsd/impl/bsdthread/pthread_canceled.c"
edit(pc,
     "long pthread_cancelable_syscall_restart(long a1, long a2, long a3, long a4, long a5, long a6, int nr)\n{\n",
     "long pthread_abortable_syscall(long a1, long a2, long a3, long a4, long a5, long a6, int nr)\n{\n"
     "\tvolatile uint8_t* slot = cancel_slot();\n\n"
     "\tif (slot == NULL || __atomic_load_n(&slot[PTHREAD_CANCEL_ABORTED_BYTE], __ATOMIC_RELAXED) != 0)\n"
     "\t\treturn linux_syscall(a1, a2, a3, a4, a5, a6, nr);\n\n"
     "\tif (__atomic_load_n(&slot[CANCEL_MARKED_BYTE], __ATOMIC_RELAXED) != 0)\n\t{\n"
     "\t\t// marked before the wait: the abort that came with the mark ends this one, unless cancellation is disabled\n"
     "\t\tif (dserver_rpc_pthread_testcancel() != 0)\n\t\t\treturn linux_syscall(a1, a2, a3, a4, a5, a6, nr);\n"
     "\t\t__atomic_store_n(&slot[PTHREAD_CANCEL_ABORTED_BYTE], 1, __ATOMIC_RELAXED);\n"
     "\t\treturn PTHREAD_SYSCALL_ABORTED;\n\t}\n\n"
     "\t// as in pthread_cancelable_syscall(): either we see the mark, or darlingserver sees us waiting and interrupts us\n"
     "\tuint8_t was_waiting = __atomic_load_n(&slot[CANCEL_WAITING_BYTE], __ATOMIC_RELAXED);\n"
     "\t__atomic_store_n(&slot[CANCEL_WAITING_BYTE], 1, __ATOMIC_RELAXED);\n"
     "\t__atomic_thread_fence(__ATOMIC_SEQ_CST);\n\n"
     "\tlong ret = linux_syscall_cancelable(a1, a2, a3, a4, a5, a6, nr, &slot[CANCEL_MARKED_BYTE]);\n\n"
     "\t__atomic_store_n(&slot[CANCEL_WAITING_BYTE], was_waiting, __ATOMIC_RELAXED);\n\n"
     "\tif (ret == -LINUX_EINTR && __atomic_load_n(&slot[CANCEL_MARKED_BYTE], __ATOMIC_RELAXED) != 0\n"
     "\t\t\t&& dserver_rpc_pthread_testcancel() == 0)\n\t{\n"
     "\t\t__atomic_store_n(&slot[PTHREAD_CANCEL_ABORTED_BYTE], 1, __ATOMIC_RELAXED);\n"
     "\t\treturn PTHREAD_SYSCALL_ABORTED;\n\t}\n"
     "\treturn ret;\n}\n\n"
     "long pthread_cancelable_syscall_restart(long a1, long a2, long a3, long a4, long a5, long a6, int nr)\n{\n")
q = "src/xnu_syscall/mach/impl/mach_sq.c"
edit(q,
     "#include <darling/emulation/xnu_syscall/bsd/impl/bsdthread/bsdthread_register.h>\n",
     "#include <darling/emulation/xnu_syscall/bsd/impl/bsdthread/bsdthread_register.h>\n"
     "#include <darling/emulation/xnu_syscall/bsd/impl/bsdthread/pthread_canceled.h>\n")
edit(q,
     "// a receive-only call through the server, the same as the generic trap does it\n",
     "// a receive's wait, which the thread's mark for cancellation ends (PTHREAD_SYSCALL_ABORTED), as XNU's\n"
     "// thread_abort_safely() ends it: the receive is then MACH_RCV_INTERRUPTED, whatever its options\n"
     "static long sq_futex_wait_rcv(uint64_t* word, uint32_t expected, const struct sq_timespec* deadline)\n{\n"
     "\treturn pthread_abortable_syscall((long) word, SQ_FUTEX_WAIT_BITSET, expected, (long) deadline, 0,\n"
     "\t\tSQ_FUTEX_BITSET_MATCH_ANY, __NR_futex);\n}\n\n"
     "// a receive-only call through the server, the same as the generic trap does it\n")
edit(q,
     "\t\t\t\tret = sq_futex_wait(&qslot->head, (uint32_t) h, &deadline);\n",
     "\t\t\t\tret = sq_futex_wait_rcv(&qslot->head, (uint32_t) h, &deadline);\n")
edit(q,
     "\t\t\tif (ret == -LINUX_EINTR && (option & MACH_RCV_INTERRUPT))\n\t\t\t{\n\t\t\t\t*result = MACH_RCV_INTERRUPTED;\n\t\t\t\treturn true;\n\t\t\t}\n\t\t\tcontinue;\n\t\t}\n\n\t\tdsq_node_t* node",
     "\t\t\tif ((ret == -LINUX_EINTR && (option & MACH_RCV_INTERRUPT)) || ret == PTHREAD_SYSCALL_ABORTED)\n\t\t\t{\n\t\t\t\t*result = MACH_RCV_INTERRUPTED;\n\t\t\t\treturn true;\n\t\t\t}\n\t\t\tcontinue;\n\t\t}\n\n\t\tdsq_node_t* node")
edit(q,
     "\t\t\t\tret = sq_futex_wait((uint64_t*) &qslot->setword, word, &deadline);\n",
     "\t\t\t\tret = sq_futex_wait_rcv((uint64_t*) &qslot->setword, word, &deadline);\n")
edit(q,
     "\t\t\telse if (ret == -LINUX_EINTR && (option & MACH_RCV_INTERRUPT))\n",
     "\t\t\telse if ((ret == -LINUX_EINTR && (option & MACH_RCV_INTERRUPT)) || ret == PTHREAD_SYSCALL_ABORTED)\n")

# The thread's cancel slot (darlingserver marks it, the emulation reads it and says there when it waits) is in the TSD
# the emulation runs with: with applehost, the kernel side's. It was found through the pthread_self of that TSD, and
# told to darlingserver through the program's own pthread (a thread libpthread started) or the kernel side's (the
# main thread): two places for one thread, so pthread_cancel ended no wait of a program's thread (darlingserver saw
# nobody waiting). Both are the current TSD's slot now, told by the thread itself; for a program of Darling's own,
# the same slot as before (its pthread's TSD is the current one).
r = "src/xnu_syscall/bsd/impl/bsdthread/bsdthread_register.c"
edit(r,
     "uintptr_t* bsdthread_cancel_marked_slot(void)\n{\n\treturn cancel_marked_slot(_pthread_getspecific_direct(_PTHREAD_TSD_SLOT_PTHREAD_SELF));\n}\n",
     "uintptr_t* bsdthread_cancel_marked_slot(void)\n{\n\treturn (uintptr_t*) _os_tsd_get_base() + __PTK_DARLING_CANCEL_MARKED;\n}\n")
edit(r,
     "\tuintptr_t* cancel_marked = cancel_marked_slot(pthread_handle);\n",
     "\t// (the thread's own: set_thread_handles runs on it, with the TSD the emulation keeps its slots in)\n"
     "\tuintptr_t* cancel_marked = bsdthread_cancel_marked_slot();\n")
edit(r,
     "static uintptr_t* cancel_marked_slot(uintptr_t pthread_handle)\n{\n\tuintptr_t tsd = pthread_handle + g_pth_regdata.tsd_offset;\n\treturn (uintptr_t*) tsd + __PTK_DARLING_CANCEL_MARKED;\n}\n\n",
     "")


# ---- the emulation's view of a thread stopped in a call (applehost's user_state_hook)
# What a debugger sees of a thread that is stopped while the emulation serves a system call of the program: the
# program's own registers at its trap (PC after the svc), as XNU shows a thread in a call, not the registers of
# applehost's code that served it, which lldb could not unwind (a backtrace ended in unnamed frames above 2^46).
c = "src/linux_premigration/signal/sigexc.c"
edit(c,
     "static void state_to_kernel(struct linux_ucontext* ctxt, void* tstate, void* fstate)\n{\n",
     "// (juicebox) applehost's: the registers of the program's call that the signal came in, while the emulation served\n"
     "// it (its general registers, and the trap's whole frame when it has one, for the vector registers), or NULL\n"
     "void* (*__darling_user_state_hook)(void* ctxt, void** call_ctxt) = 0;\n\n"
     "// The registers a debugger is shown of a thread a signal stopped, and that it may change: the program's at its trap\n"
     "// when the signal came in while the emulation served a call of the program's, as XNU shows a thread in a call\n"
     "static void user_view(struct linux_ucontext* ctxt, struct linux_gregset** gregs, void** vregs)\n{\n"
     "\t*gregs = &ctxt->uc_mcontext.gregs;\n\t*vregs = ctxt->uc_mcontext.__reserved;\n"
     "#if defined(__aarch64__) || defined(__arm64__)\n"
     "\tvoid* call_ctxt = NULL;\n"
     "\tstruct linux_gregset* user = __darling_user_state_hook ? __darling_user_state_hook(ctxt, &call_ctxt) : NULL;\n"
     "\tif (user != NULL)\n\t{\n\t\t*gregs = user;\n"
     "\t\tif (call_ctxt != NULL)\n\t\t\t*vregs = ((struct linux_ucontext*) call_ctxt)->uc_mcontext.__reserved;\n\t}\n"
     "#endif\n}\n\n"
     "static void state_to_kernel(struct linux_ucontext* ctxt, void* tstate, void* fstate)\n{\n")
edit(c,
     "\tmcontext_to_thread_state(&ctxt->uc_mcontext.gregs, (arm_thread_state64_t*) tstate);\n"
     "\tmcontext_to_float_state(ctxt->uc_mcontext.__reserved, (arm_neon_state64_t_linux*) fstate);\n",
     "\tstruct linux_gregset* gregs;\n\tvoid* vregs;\n\tuser_view(ctxt, &gregs, &vregs);\n"
     "\tmcontext_to_thread_state(gregs, (arm_thread_state64_t*) tstate);\n"
     "\tmcontext_to_float_state(vregs, (arm_neon_state64_t_linux*) fstate);\n")
edit(c,
     "\tthread_state_to_mcontext((const arm_thread_state64_t*) tstate, &ctxt->uc_mcontext.gregs);\n"
     "\tfloat_state_to_mcontext((const arm_neon_state64_t_linux*) fstate, ctxt->uc_mcontext.__reserved);\n",
     "\tstruct linux_gregset* gregs;\n\tvoid* vregs;\n\tuser_view(ctxt, &gregs, &vregs);\n"
     "\tthread_state_to_mcontext((const arm_thread_state64_t*) tstate, gregs);\n"
     "\tfloat_state_to_mcontext((const arm_neon_state64_t_linux*) fstate, vregs);\n")

t = "src/xnu_syscall/bsd/bsd_syscall_table.c"
edit(t, "\tvoid (**thread_ports)(int);\n};", "\tvoid (**thread_ports)(int);\n\tvoid* (**user_state)(void*, void**);\n};")
edit(t, "\t\t&__darling_thread_ports_hook,\n\t};", "\t\t&__darling_thread_ports_hook,\n\t\t&__darling_user_state_hook,\n\t};")
edit(t, "extern void (*__darling_thread_ports_hook)(int);\n",
     "extern void (*__darling_thread_ports_hook)(int);\nextern void* (*__darling_user_state_hook)(void*, void**);\n")


# ---- PT_TRACE_ME's signal stops
# PT_TRACE_ME's signal stops, as XNU has them for a traced process that is not in exception mode (PT_ATTACHEXC's):
# a signal that is about to take effect stops the process instead, its tracer's wait reports that signal, and
# PT_CONTINUE delivers the signal it is given (0: none). A program started with PT_TRACE_ME (a debugger's launch, the
# way gdb and many test runners start one) died of the SIGTRAP its exec raises: nothing stopped it for the tracer.
# Linux stops a process only with SIGSTOP, so darlingserver keeps which signal a stop is for (ptrace_stop), and the
# tracer's wait4 reports that one, asking Linux for the stops of the children it traces.
# --- the emulation: the traced process stops, its tracer continues it and waits for it
p = "src/xnu_syscall/bsd/impl/misc/ptrace.c"
edit(p,
     "// Processes this process attached to; 0 marks a free slot.\n",
     "// (juicebox) set when this process may be traced the signal way (PT_TRACE_ME, a stop for its tracer): its signals\n"
     "// then ask darlingserver whether they stop it (ptrace_stop). A hint only (a fork's child has it too): the server says.\n"
     "bool ptrace_traced_hint;\n\n"
     "// Processes this process attached to; 0 marks a free slot.\n")
edit(p,
     "\t\t\t//return ret;\n\t\t\tcmd = \"PT_PTRACE_ME\"; break;\n",
     "\t\t\tptrace_traced_hint = true;\n\t\t\t//return ret;\n\t\t\tcmd = \"PT_PTRACE_ME\"; break;\n")
edit(p,
     "\t\tcase XNU_PT_CONTINUE:\n\t\t{\n\t\t\tret = sys_kill(pid, SIGCONT, 1);\n",
     "\t\tcase XNU_PT_CONTINUE:\n\t\t{\n"
     "\t\t\t// the signal it is to deliver as it goes on (data; 0: none), if it stopped for this tracer\n"
     "\t\t\tint32_t unused;\n"
     "\t\t\tdserver_rpc_ptrace_stop(pid, 2, data > 0 ? data : 0, &unused);\n"
     "\t\t\tret = sys_kill(pid, SIGCONT, 1);\n")
edit("include/xnu_syscall/bsd/impl/misc/ptrace.h",
     "#endif",
     "#include <stdbool.h>\n\n// (juicebox) this process may be traced the signal way (see ptrace.c)\nextern bool ptrace_traced_hint;\n\n#endif")

s = "src/linux_premigration/signal/sigexc.c"
edit(s,
     "\tif (!bsd_signum)\n\t{\n\t\tkern_printf(\"sigexc: drop signal\\n\");\n\t\tgoto out;\n\t}\n\n\tlinux_signum = signum_bsd_to_linux(bsd_signum);\n",
     "\tif (!bsd_signum)\n\t{\n\t\tkern_printf(\"sigexc: drop signal\\n\");\n\t\tgoto out;\n\t}\n\n"
     "\t// a process traced the signal way (PT_TRACE_ME) stops for its tracer instead, as in XNU, and goes on with the\n"
     "\t// signal the tracer's PT_CONTINUE gives (0: none). A SIGTRAP always asks: the one an exec raises for a traced\n"
     "\t// process comes before this process could know it is traced.\n"
     "\tif (bsd_signum != SIGKILL && (ptrace_traced_hint || bsd_signum == SIGTRAP))\n\t{\n"
     "\t\tint32_t stop = 0;\n"
     "\t\tif (dserver_rpc_ptrace_stop(0, 0, bsd_signum, &stop) >= 0 && stop)\n\t\t{\n"
     "\t\t\tptrace_traced_hint = true;\n"
     "\t\t\tLINUX_SYSCALL(__NR_kill, LINUX_SYSCALL0(__NR_getpid), LINUX_SIGSTOP); // the tracer's wait sees it\n"
     "\t\t\tint32_t deliver = 0;\n"
     "\t\t\tif (dserver_rpc_ptrace_stop(0, 1, 0, &deliver) < 0)\n\t\t\t\tdeliver = bsd_signum;\n"
     "\t\t\tbsd_signum = deliver;\n"
     "\t\t\tif (!bsd_signum)\n\t\t\t{\n\t\t\t\tkern_printf(\"sigexc: the tracer dropped the signal\\n\");\n\t\t\t\tgoto out;\n\t\t\t}\n"
     "\t\t}\n\t\telse\n\t\t\tptrace_traced_hint = false;\n\t}\n\n"
     "\tlinux_signum = signum_bsd_to_linux(bsd_signum);\n")
edit(s,
     "#include <darling/emulation/linux_premigration/signal/sigexc.h>\n",
     "#include <darling/emulation/linux_premigration/signal/sigexc.h>\n#include <darling/emulation/xnu_syscall/bsd/impl/misc/ptrace.h>\n")

w = "src/xnu_syscall/bsd/impl/process/wait4.c"
edit(w,
     "\tlinux_options = waitopts_bsd_to_linux(options);\n\nrestart:\n"
     "\tret = LINUX_SYSCALL_C(cancelable, __NR_wait4, pid, status, linux_options, rusage);\n",
     "\tlinux_options = waitopts_bsd_to_linux(options);\n"
     "\t// the stops of a child that this process traces are reported whether asked for or not, as in XNU (Linux\n"
     "\t// reports them with WUNTRACED only); a stop of another child that was not asked for is passed over\n"
     "\tconst bool untraced = (linux_options & 2 /* WUNTRACED */) != 0;\n"
     "\tlinux_options |= 2 /* WUNTRACED */;\n\nrestart:\n"
     "\tret = LINUX_SYSCALL_C(cancelable, __NR_wait4, pid, status, linux_options, rusage);\n"
     "\tif (ret > 0 && (*status & 0xff) == 0x7f && *status != 0xffff)\n\t{\n"
     "\t\t// stopped: for its tracer (this process), with the signal it stopped for; or not ours to report\n"
     "\t\tint32_t stop_signal = 0;\n"
     "\t\tif (dserver_rpc_ptrace_stop(ret, 3, 0, &stop_signal) >= 0 && stop_signal > 0)\n"
     "\t\t\t*status = (signum_bsd_to_linux(stop_signal) << 8) | 0x7f;\n"
     "\t\telse if (!untraced)\n"
     "\t\t\t// (Linux reports a stop once: the next wait has the child's exit, say, which a stop of a child spawned to\n"
     "\t\t\t// start suspended came before; answering 0 to a WNOHANG wait there told launchd a child that had ended\n"
     "\t\t\t// had not)\n"
     "\t\t\tgoto restart;\n\t}\n")
edit(w,
     "#include <darling/emulation/xnu_syscall/bsd/helper/bsdthread/cancelable.h>\n",
     "#include <darling/emulation/xnu_syscall/bsd/helper/bsdthread/cancelable.h>\n\n#include <darlingserver/rpc.h>\n")

root = SERVER

# a breakpoint's PC in its exception (see above)
edit("duct-tape/src/thread.c",
     "#if defined(__aarch64__)\n\t\t\tcodes[0] = EXC_ARM_BREAKPOINT;\n#else\n",
     "#if defined(__aarch64__)\n\t\t\tcodes[0] = EXC_ARM_BREAKPOINT;\n"
     "\t\t\tcodes[1] = signal_address; // a breakpoint's PC, as XNU gives it; 0 for a single step\n#else\n")


# --- darlingserver: the call, and what it keeps per process
# (last in the list, after install.sh's real_ids, so that no call's number moves)
edit("scripts/generate-rpc-wrappers.py",
     "\t\t('kept_uid', 'int32_t'),\n\t\t('kept_gid', 'int32_t'),\n\t]),\n]\n",
     "\t\t('kept_uid', 'int32_t'),\n\t\t('kept_gid', 'int32_t'),\n\t]),\n\n"
     "\t# juicebox: PT_TRACE_ME's signal stops (see call.cpp, PtraceStop)\n"
     "\t('ptrace_stop', [\n\t\t('target', 'int32_t'),\n\t\t('mode', 'int32_t'),\n\t\t('signum', 'int32_t'),\n"
     "\t], [\n\t\t('result', 'int32_t'),\n\t]),\n]\n")

c = "src/call.cpp"
edit(c,
     "void DarlingServer::Call::PtraceSigexc::processCall() {\n",
     "// (juicebox) The signal stops of a process traced the signal way (PT_TRACE_ME, PT_ATTACH): the signal it stopped for,\n"
     "// which its tracer's wait reports (Linux stops a process only with SIGSTOP), and the one the tracer continued it with.\n"
     "// Not for a process in exception mode (PT_ATTACHEXC): its signals are Mach exceptions.\n"
     "namespace {\n"
     "\tstruct PtraceStopState {\n\t\tint32_t stopSignal = 0;\n\t\tint32_t continueSignal = 0;\n\t\tbool continued = false;\n\t\tbool sigexc = false;\n\t};\n"
     "\tstd::mutex ptraceStopsLock;\n"
     "\tstd::map<std::weak_ptr<DarlingServer::Process>, PtraceStopState, std::owner_less<std::weak_ptr<DarlingServer::Process>>> ptraceStops;\n\n"
     "\t// (with ptraceStopsLock held) the state of a process, the entries of processes that are gone dropped\n"
     "\tPtraceStopState& ptraceStopState(const std::shared_ptr<DarlingServer::Process>& process) {\n"
     "\t\tfor (auto it = ptraceStops.begin(); it != ptraceStops.end(); ) {\n"
     "\t\t\tif (it->first.expired())\n\t\t\t\tit = ptraceStops.erase(it);\n\t\t\telse\n\t\t\t\t++it;\n\t\t}\n"
     "\t\treturn ptraceStops[process];\n\t}\n"
     "};\n\n"
     "void DarlingServer::Call::PtraceSigexc::processCall() {\n")
edit(c,
     "\t\t\tdtape_task_set_sigexc_enabled(process->_dtapeTask, _body.enabled);\n",
     "\t\t\tdtape_task_set_sigexc_enabled(process->_dtapeTask, _body.enabled);\n"
     "\t\t\t{\n\t\t\t\tstd::unique_lock lock(ptraceStopsLock);\n\t\t\t\tptraceStopState(process).sigexc = _body.enabled;\n\t\t\t}\n")
edit(c,
     "void DarlingServer::Call::ThreadSuspended::processCall() {\n",
     "// mode 0, the traced process: it is to stop for `signum` (result 1), unless it is not traced the signal way (0).\n"
     "// mode 1, the traced process, as it goes on: the signal to deliver (the tracer's, from PT_CONTINUE; its own, if\n"
     "//         something else continued it). mode 2, the tracer (PT_CONTINUE): `target` is to deliver `signum`.\n"
     "// mode 3, the tracer (wait): the signal `target` stopped for, or 0.\n"
     "void DarlingServer::Call::PtraceStop::processCall() {\n"
     "\tint code = 0;\n\tint32_t result = 0;\n"
     "\tauto thread = _thread.lock();\n"
     "\tauto self = thread ? thread->process() : nullptr;\n"
     "\tstd::shared_ptr<Process> target = nullptr;\n"
     "\tif (_body.mode == 0 || _body.mode == 1) {\n\t\ttarget = self;\n"
     "\t} else if (auto maybeTarget = processRegistry().lookupEntryByNSID(_body.target)) {\n"
     "\t\ttarget = *maybeTarget;\n\t}\n\n"
     "\tif (!self || !target) {\n\t\tcode = ESRCH;\n"
     "\t} else {\n"
     "\t\tauto tracer = target->tracerProcess();\n"
     "\t\tstd::unique_lock lock(ptraceStopsLock);\n"
     "\t\tauto& state = ptraceStopState(target);\n"
     "\t\tswitch (_body.mode) {\n"
     "\t\t\tcase 0:\n"
     "\t\t\t\tif (tracer && !state.sigexc) {\n"
     "\t\t\t\t\tstate.stopSignal = _body.signum;\n\t\t\t\t\tstate.continueSignal = 0;\n\t\t\t\t\tstate.continued = false;\n\t\t\t\t\tresult = 1;\n\t\t\t\t}\n"
     "\t\t\t\tbreak;\n"
     "\t\t\tcase 1:\n"
     "\t\t\t\tresult = state.continued ? state.continueSignal : state.stopSignal;\n"
     "\t\t\t\tstate.stopSignal = 0;\n\t\t\t\tstate.continueSignal = 0;\n\t\t\t\tstate.continued = false;\n"
     "\t\t\t\tbreak;\n"
     "\t\t\tcase 2:\n"
     "\t\t\t\tif (tracer != self) {\n\t\t\t\t\tcode = EPERM;\n\t\t\t\t} else {\n"
     "\t\t\t\t\tstate.continueSignal = _body.signum;\n\t\t\t\t\tstate.continued = true;\n\t\t\t\t}\n"
     "\t\t\t\tbreak;\n"
     "\t\t\tcase 3:\n"
     "\t\t\t\tif (tracer == self)\n\t\t\t\t\tresult = state.stopSignal;\n"
     "\t\t\t\tbreak;\n"
     "\t\t\tdefault:\n\t\t\t\tcode = EINVAL;\n"
     "\t\t}\n\t}\n\n"
     "\t_sendReply(code, result);\n};\n\n"
     "void DarlingServer::Call::ThreadSuspended::processCall() {\n")


print("patch-tracing.py: applied")
