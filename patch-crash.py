#!/usr/bin/env python3
# What a crash report needs of the kernel (docs/tracing.md, "Crash reports"): the emulation and darlingserver.
#
# On macOS a process that crashes is reported by ReportCrash (com.apple.ReportCrash in the user's gui domain,
# com.apple.ReportCrash.Root in the system's). launchd gives every process it starts the reporter's port as its task
# exception port for EXC_RESOURCE and EXC_CORPSE_NOTIFY, through posix_spawn's exception-port action
# (posix_spawnattr_setexceptionports_np), and the kernel tells that port of the crash once the process is dead.
# Measured on a Mac (macOS 27, Xcode 27.2 VM): mask 0x2800, behavior EXCEPTION_IDENTITY_PROTECTED | MACH_EXCEPTION_CODES
# | MACH_EXCEPTION_BACKTRACE_PREFERRED, on every process; no handler for EXC_CRASH.
#
# 1. posix_spawn's exception-port action (PSPA_EXCEPTION). The emulation's posix_spawn did the special-port action
#    only, and said "port action 1 not supported" for this one, so no process had the reporter's port. Port names do
#    not survive fork() here, but a task's exception ports are inherited by its child (ipc_task_init) and kept across
#    exec, as XNU's are; so, as for special ports, the parent sets them on itself around the fork and puts its own back
#    after it, and with POSIX_SPAWN_SETEXEC they are set on this task before the exec.
#   patch-crash.py <darling checkout>       (run by install.sh before its build)
import sys

import patchedit

D = sys.argv[1]


# (patchedit.py: done when the new text is there; an earlier version of it is brought up to this one; a version of it
# that the edit does not list, found by its marker, fails)
def edit(path, old, new, marker, earlier=()):
    patchedit.edit(path, old, new, earlier=earlier, marker=marker)


SPAWN = D + "/src/external/xnu/darling/src/libsystem_kernel/emulation/src/xnu_syscall/bsd/impl/process/posix_spawn.c"

# the action's number, the calls, and the set-and-restore of a task's exception ports
edit(SPAWN, "#define PSPA_SPECIAL 0\n",
     "#define PSPA_SPECIAL 0\n#define PSPA_EXCEPTION 1 // (juicebox: exception ports)\n", "PSPA_EXCEPTION 1")
edit(SPAWN, "static void spawn_restore_ports(const struct spawn_saved_port* saved, int nsaved)\n",
     """// (juicebox: exception ports) posix_spawnattr_setexceptionports_np: launchd gives each process the crash reporter's
// port this way (patch-crash.py). The parent sets them on itself around the fork, since the child inherits a task's
// exception ports, and puts back the ones it had; with `saved` NULL they are just set (POSIX_SPAWN_SETEXEC).
extern kern_return_t task_swap_exception_ports(mach_port_t task, unsigned int exception_mask, mach_port_t new_port,
	int new_behavior, int new_flavor, unsigned int* masks, unsigned int* masksCnt, mach_port_t* old_handlers,
	int* old_behaviors, int* old_flavors);
extern kern_return_t task_set_exception_ports(mach_port_t task, unsigned int exception_mask, mach_port_t new_port,
	int behavior, int new_flavor);

#define SPAWN_SAVED_EXC 32

struct spawn_saved_exc
{
	unsigned int mask;
	mach_port_t port;
	int behavior;
	int flavor;
};

static int spawn_set_exc_ports(struct spawn_port_actions* acts, struct spawn_saved_exc* saved)
{
	int i, nsaved = 0;
	for (i = 0; i < acts->pspa_count; i++)
	{
		const struct spawn_port_action* act = &acts->pspa_actions[i];
		if (act->port_type != PSPA_EXCEPTION)
			continue;
		if (saved == NULL)
		{
			task_set_exception_ports(mach_task_self_, act->mask, act->new_port, act->behavior, act->flavor);
			continue;
		}
		unsigned int masks[SPAWN_SAVED_EXC], n = SPAWN_SAVED_EXC - nsaved;
		mach_port_t ports[SPAWN_SAVED_EXC];
		int behaviors[SPAWN_SAVED_EXC], flavors[SPAWN_SAVED_EXC];
		if (n == 0 || task_swap_exception_ports(mach_task_self_, act->mask, act->new_port, act->behavior, act->flavor,
				masks, &n, ports, behaviors, flavors) != KERN_SUCCESS)
			continue;
		for (unsigned int j = 0; j < n && nsaved < SPAWN_SAVED_EXC; j++)
			saved[nsaved++] = (struct spawn_saved_exc) { masks[j], ports[j], behaviors[j], flavors[j] };
	}
	return nsaved;
}

static void spawn_restore_exc_ports(const struct spawn_saved_exc* saved, int nsaved)
{
	// in the order they were saved: a later action's entries are the earlier ones' replacements
	for (int i = nsaved - 1; i >= 0; i--)
	{
		task_set_exception_ports(mach_task_self_, saved[i].mask, saved[i].port, saved[i].behavior, saved[i].flavor);
		if (saved[i].port != MACH_PORT_NULL)
			mach_port_deallocate(mach_task_self_, saved[i].port);
	}
}

static void spawn_restore_ports(const struct spawn_saved_port* saved, int nsaved)
""", "spawn_set_exc_ports(struct")
# spawn_set_ports leaves the action to spawn_set_exc_ports
edit(SPAWN, "\t\t\tcase PSPA_IMP_WATCHPORTS:\n",
     "\t\t\tcase PSPA_EXCEPTION: // (juicebox: exception ports) spawn_set_exc_ports\n\t\t\t\tbreak;\n"
     "\t\t\tcase PSPA_IMP_WATCHPORTS:\n", "case PSPA_EXCEPTION:")
edit(SPAWN, "\tint nsaved_ports = 0;\n",
     "\tint nsaved_ports = 0;\n\tstruct spawn_saved_exc saved_exc[SPAWN_SAVED_EXC]; // (juicebox: exception ports)\n"
     "\tint nsaved_exc = 0;\n", "int nsaved_exc = 0;")
edit(SPAWN, "\t\tnsaved_ports = spawn_set_ports(port_actions, false, saved_ports);\n",
     "\t{\n\t\tnsaved_ports = spawn_set_ports(port_actions, false, saved_ports);\n"
     "\t\tnsaved_exc = spawn_set_exc_ports(port_actions, saved_exc); // (juicebox: exception ports)\n\t}\n",
     "nsaved_exc = spawn_set_exc_ports(")
edit(SPAWN, "\t\t\tspawn_set_ports(port_actions, true, NULL);\n",
     "\t\t{\n\t\t\tspawn_set_ports(port_actions, true, NULL);\n"
     "\t\t\tspawn_set_exc_ports(port_actions, NULL); // (juicebox: exception ports)\n\t\t}\n",
     "spawn_set_exc_ports(port_actions, NULL)")
edit(SPAWN, "\t\tif (nsaved_ports > 0)\n\t\t\tspawn_restore_ports(saved_ports, nsaved_ports);\n",
     "\t\tif (nsaved_ports > 0)\n\t\t\tspawn_restore_ports(saved_ports, nsaved_ports);\n"
     "\t\tif (nsaved_exc > 0) // (juicebox: exception ports)\n\t\t\tspawn_restore_exc_ports(saved_exc, nsaved_exc);\n",
     "spawn_restore_exc_ports(saved_exc, nsaved_exc);\n")
# 2. MACH_EXCEPTION_BACKTRACE_PREFERRED (0x20000000), which launchd asks for with the reporter's port. darlingserver's
#    XNU predates it, so task_set_exception_ports (and the host's, and the thread's) refused the behavior as
#    KERN_INVALID_ARGUMENT and launchd's port never took. As in XNU 10002 it is a modifier, part of MACH_EXCEPTION_MASK.
#    It asks for a lighter corpse where one can be made; a full one is what XNU sends otherwise, and the only kind here.
EXC_TYPES = D + "/src/external/darlingserver/duct-tape/xnu/osfmk/mach/exception_types.h"
edit(EXC_TYPES, "#define MACH_EXCEPTION_MASK             (MACH_EXCEPTION_CODES | MACH_EXCEPTION_ERRORS)\n",
     "// (juicebox: backtrace preferred) as xnu://10002.1.13/osfmk/mach/exception_types.h (patch-crash.py)\n"
     "#define MACH_EXCEPTION_BACKTRACE_PREFERRED 0x20000000\n"
     "#define MACH_EXCEPTION_MASK             (MACH_EXCEPTION_CODES | MACH_EXCEPTION_ERRORS | \\\n"
     "                                         MACH_EXCEPTION_BACKTRACE_PREFERRED)\n",
     "juicebox: backtrace preferred")

# 3. Corpses, as far as a crash report needs one: XNU's proc_prepareexit() offers a process that dies of a crash signal
#    (SA_CORE: SIGQUIT, SIGILL, SIGTRAP, SIGABRT, SIGEMT, SIGFPE, SIGBUS, SIGSEGV, SIGSYS) as EXC_CRASH first, with code
#    (signal << 24) | (exception << 20) | (code & 0xfffff) of the Mach exception that became the signal, and subcode its
#    subcode; if nothing handles that, it makes the dead task a corpse, fills in its crash information (kcdata,
#    populate_corpse_crashinfo() in bsd/kern/kern_exit.c) and tells the task's (or the host's) EXC_CORPSE_NOTIFY handler,
#    with codes {EXC_CRASH, 0} (task_deliver_crash_notification()); the handler (ReportCrash) maps the crash information
#    with task_map_corpse_info_64() and reads the corpse's threads and memory through its task port.
#    Here a process is a Linux process that can't be kept after it dies, so the corpse is the dying process itself,
#    held: the emulation's signal handler, about to let a crash signal take its default action, asks darlingserver
#    (crash_notify) first, which does the above on the crashing thread and answers once the handler has answered, or
#    the time is up (a firm timeout: ReportCrash may never answer), and the process then dies as before. Its other
#    threads go on meanwhile (XNU's corpse has none running). Never for launchd (Darwin PID 1): a hung PID 1 is worse
#    than a missing report.
#    The boot switch: JUICEBOX_CRASH_REPORTS in darlingserver's environment: 0 turns it off; a number is the timeout in
#    seconds; unset, off (the boot's own crashes make it costly for now: docs/tracing.md). Only crashing processes
#    pay; the others make no call.
DS = D + "/src/external/darlingserver"

# duct-tape: the Mach exception that became the thread's signal (XNU's uu_exception, uu_code, uu_subcode)
edit(DS + "/duct-tape/internal-include/darlingserver/duct-tape/thread.h", "\tbool processing_signal;\n",
     "\tbool processing_signal;\n"
     "\t// (juicebox: crash reports) the Mach exception that became the thread's signal, as XNU's uthread keeps it\n"
     "\t// (uu_exception, uu_code, uu_subcode), for a crash report; 0 for a signal that came from no exception\n"
     "\tint crash_exception;\n\tint64_t crash_code;\n\tint64_t crash_subcode;\n"
     "\t// (juicebox: crash reports) while it is held for its crash report: when the waits for the reporter end\n"
     "\tuint64_t crash_deadline;\n", "int crash_exception;")
TC = DS + "/duct-tape/src/thread.c"
edit(TC, "\t// the thread's user state has been captured and it parks before it returns to user code if it is suspended\n",
     "\t// (juicebox: crash reports) a signal of its own; handle_ux_exception() records the exception it came from\n"
     "\tthread->crash_exception = 0;\n\tthread->crash_code = 0;\n\tthread->crash_subcode = 0;\n\n"
     "\t// the thread's user state has been captured and it parks before it returns to user code if it is suspended\n",
     "a signal of its own; handle_ux_exception() records")
edit(TC, "\tint ux_signal = ux_exception(exception, code, subcode);\n",
     "\tint ux_signal = ux_exception(exception, code, subcode);\n"
     "\tthread->crash_exception = exception; // (juicebox: crash reports)\n"
     "\tthread->crash_code = code;\n\tthread->crash_subcode = subcode;\n",
     "thread->crash_exception = exception;")

edit(TC, "\tthread->context = context;\n\tthread->processing_signal = false;\n",
     "\tthread->context = context;\n\tthread->processing_signal = false;\n"
     "\tthread->crash_exception = 0; // (juicebox: crash reports)\n\tthread->crash_code = 0;\n\tthread->crash_subcode = 0;\n"
     "\tthread->crash_deadline = 0;\n",
     "\tthread->crash_exception = 0; // (juicebox: crash reports)\n")

# duct-tape: the task's crash information while it is being reported
edit(DS + "/duct-tape/internal-include/darlingserver/duct-tape/task.h", "\tint32_t kept_real_gid;\n",
     "\tint32_t kept_real_gid;\n"
     "\t// (juicebox: crash reports) the crash information (kcdata) of the task as it dies of a crash, or NULL\n"
     "\tvoid* corpse_info;\n\tsize_t corpse_info_size;\n", "void* corpse_info;")
TK = DS + "/duct-tape/src/task.c"
edit(TK, "\ttask->kept_real_uid = parent_task ? parent_task->kept_real_uid : -1;\n",
     "\ttask->kept_real_uid = parent_task ? parent_task->kept_real_uid : -1;\n"
     "\ttask->corpse_info = NULL; // (juicebox: crash reports)\n\ttask->corpse_info_size = 0;\n",
     "task->corpse_info = NULL; // (juicebox: crash reports)")
edit(TK, "\tdtape_psynch_task_destroy(task);\n",
     "\tdtape_psynch_task_destroy(task);\n"
     "\tfree(task->corpse_info); // (juicebox: crash reports)\n\ttask->corpse_info = NULL;\n",
     "free(task->corpse_info);")
edit(TK,
     "kern_return_t task_map_corpse_info_64(task_t task, task_t corpse_task, mach_vm_address_t* kcd_addr_begin, mach_vm_size_t* kcd_size) {\n"
     "\t// x86Sim: guest-reachable through MIG; was dtape_stub_unsafe (a guest call aborted darlingserver and every process).\n"
     "\t// There are no corpses (task_generate_corpse() fails), so corpse_task never is one.\n"
     "\treturn KERN_INVALID_ARGUMENT;\n};\n",
     "// (juicebox: crash reports) the crash information of a task that is being reported (dtape_thread_crash_notify()),\n"
     "// copied into `task` (the caller: XNU maps it there): its address and size\n"
     "kern_return_t task_map_corpse_info_64(task_t task, task_t corpse_task, mach_vm_address_t* kcd_addr_begin, mach_vm_size_t* kcd_size) {\n"
     "\tif (task == TASK_NULL || corpse_task == TASK_NULL || kcd_addr_begin == NULL || kcd_size == NULL)\n"
     "\t\treturn KERN_INVALID_ARGUMENT;\n"
     "\tdtape_task_t* corpse = dtape_task_for_xnu_task(corpse_task);\n"
     "\tdtape_task_t* to = dtape_task_for_xnu_task(task);\n"
     "\tvoid* info = corpse->corpse_info;\n\tsize_t size = corpse->corpse_info_size;\n"
     "\tif (info == NULL)\n\t\treturn KERN_INVALID_ARGUMENT; // (not a corpse, as XNU answers)\n"
     "\tuintptr_t address = dtape_hooks->task_allocate_pages(to->context, 1 /* (it is at most 4 KiB: dtape_thread_crash_notify()) */, VM_PROT_READ | VM_PROT_WRITE, 0, 0);\n"
     "\tif (address == 0)\n\t\treturn KERN_RESOURCE_SHORTAGE;\n"
     "\tif (!dtape_hooks->task_write_memory(to->context, address, info, size))\n\t\treturn KERN_FAILURE;\n"
     "\t*kcd_addr_begin = address;\n\t*kcd_size = size;\n"
     "\tdtape_log_debug(\"crash report: task_map_corpse_info: %zu bytes at 0x%lx\", size, (unsigned long) address);\n"
     "\treturn KERN_SUCCESS;\n};\n",
     "the crash information of a task that is being reported")
edit(TK,
     "kern_return_t task_map_corpse_info(task_t task, task_t corpse_task, vm_address_t* kcd_addr_begin, uint32_t* kcd_size) {\n"
     "\t// x86Sim: guest-reachable through MIG; was dtape_stub_unsafe (a guest call aborted darlingserver and every process).\n"
     "\t// There are no corpses (task_generate_corpse() fails), so corpse_task never is one.\n"
     "\treturn KERN_INVALID_ARGUMENT;\n};\n",
     "kern_return_t task_map_corpse_info(task_t task, task_t corpse_task, vm_address_t* kcd_addr_begin, uint32_t* kcd_size) {\n"
     "\t// (juicebox: crash reports) as task_map_corpse_info_64()\n"
     "\tmach_vm_address_t address = 0;\n\tmach_vm_size_t size = 0;\n"
     "\tkern_return_t kr = task_map_corpse_info_64(task, corpse_task, &address, &size);\n"
     "\tif (kr == KERN_SUCCESS) {\n\t\t*kcd_addr_begin = (vm_address_t) address;\n\t\t*kcd_size = (uint32_t) size;\n\t}\n"
     "\treturn kr;\n};\n",
     "// (juicebox: crash reports) as task_map_corpse_info_64()")

# duct-tape: the notification
edit(DS + "/duct-tape/include/darlingserver/duct-tape.h",
     "void dtape_task_copy_sigexc(dtape_task_t* task, dtape_task_t* from);\n",
     "void dtape_task_copy_sigexc(dtape_task_t* task, dtape_task_t* from);\n"
     "// (juicebox: crash reports) what the server knows of a process that dies of a crash, for its crash information\n"
     "typedef struct dtape_crashinfo {\n"
     "\tint32_t pid;\n\tint32_t ppid;\n\tuint32_t uid;\n\tuint32_t gid;\n\tint32_t argc;\n\tint32_t argslen;\n"
     "\tint64_t start_sec;\n\tint64_t start_usec;\n\tuint8_t uuid[16];\n\tuint64_t unique_id;\n\tuint64_t parent_unique_id;\n"
     "\tuint32_t proc_flags;\n\tuint32_t cs_flags;\n\tint32_t cpu_type;\n\tchar name[17];\n\tchar path[1024];\n"
     "} dtape_crashinfo_t;\n"
     "// (juicebox: crash reports) the current thread's process dies of `bsd_signal`: offers it as EXC_CRASH, then tells the\n"
     "// EXC_CORPSE_NOTIFY handler, as XNU does for a corpse; 0: no one took it, 1: a handler answered, 2: the time ran out\n"
     "int dtape_thread_crash_notify(dtape_thread_t* thread, int bsd_signal, const dtape_crashinfo_t* info, uint32_t timeout_seconds);\n",
     "dtape_thread_crash_notify(")
edit(TC, "extern int ux_exception(int exception, mach_exception_code_t code, mach_exception_subcode_t subcode);\n",
     r"""// (juicebox: crash reports) dtape_thread_crash_notify(): the crash information as XNU's populate_corpse_crashinfo()
// writes it (bsd/kern/kern_exit.c; types from osfmk/kern/kcdata.h): each item a 16-byte header (type, size padded to
// 16, flags: the padding | KCDATA_FLAGS_STRUCT_HAS_PADDING), between a crash-info begin and a buffer end
#define JB_KCDATA_BEGIN_CRASHINFO 0xDEADF157u
#define JB_KCDATA_BUFFER_END 0xF19158EDu
#define JB_KCDATA_HAS_PADDING 0x80u

static void crash_kc_put(uint8_t* buf, size_t cap, size_t* used, uint32_t type, const void* data, uint32_t size, uint64_t flags) {
	uint32_t padded = (size + 15) & ~15u;
	if (*used + 16 + padded > cap)
		return;
	uint8_t* item = buf + *used;
	memcpy(item, &type, 4);
	memcpy(item + 4, &padded, 4);
	memcpy(item + 8, &flags, 8);
	memset(item + 16, 0, padded);
	if (size > 0)
		memcpy(item + 16, data, size);
	*used += 16 + padded;
}

static void crash_kc_item(uint8_t* buf, size_t cap, size_t* used, uint32_t type, const void* data, uint32_t size) {
	crash_kc_put(buf, cap, used, type, data, size, (((size + 15) & ~15u) - size) | JB_KCDATA_HAS_PADDING);
}

// the send rights to a task's ports (control, read, inspect, name): those the reporter takes, it gives back when done
static unsigned int crash_task_send_rights(task_t task) {
	unsigned int rights = 0;
	for (int flavor = 0; flavor < TASK_SELF_PORT_COUNT; flavor++) {
		ipc_port_t port = task->itk_task_ports[flavor];
		if (IP_VALID(port))
			rights += port->ip_srights;
	}
	return rights;
}

// The time the crashing thread may wait for its reporter, as a deadline (absolute time) on the thread itself: the
// kernel's wait for the reporter's reply (mach_msg_rpc_from_kernel()) takes what is left of it as its receive timeout,
// and so do the waits here. (It was a thread_call that aborted the thread; with crashes coming in bursts its workers
// came and went, and darlingserver died now and then, of three different faults, only with crash reports on.)
mach_msg_timeout_t dtape_thread_rpc_timeout(thread_t xthread) {
	dtape_thread_t* thread = dtape_thread_for_xnu_thread(xthread);
	if (thread == NULL || thread->crash_deadline == 0)
		return 0;
	uint64_t now = mach_absolute_time();
	if (now >= thread->crash_deadline)
		return 1;
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(thread->crash_deadline - now, &ns);
	return (mach_msg_timeout_t) (ns / 1000000 + 1);
}

static bool crash_deadline_passed(dtape_thread_t* thread) {
	return mach_absolute_time() >= thread->crash_deadline;
}

int dtape_thread_crash_notify(dtape_thread_t* thread, int bsd_signal, const dtape_crashinfo_t* info, uint32_t timeout_seconds) {
	thread_t xthread = &thread->xnu_thread;
	dtape_task_t* task = dtape_task_for_thread(thread);
	if (xthread != current_thread())
		return 0;

	// as proc_prepareexit(): what the crash reporter finds in code[0] (signal, exception type, the code's low 20 bits)
	mach_exception_data_type_t code[EXCEPTION_CODE_MAX];
	code[0] = ((bsd_signal & 0xff) << 24) | ((thread->crash_exception & 0x0f) << 20) | ((int) thread->crash_code & 0xfffff);
	code[1] = thread->crash_subcode;

	// the thread's state, as for a signal (dtape_thread_process_signal()): captured, so thread_get_state() answers it
	dtape_mutex_lock(&thread->suspension_mutex);
	thread->processing_signal = true;
	dtape_mutex_unlock(&thread->suspension_mutex);
	dtape_condvar_signal(&thread->suspension_condvar, SIZE_MAX);
	// held, as a corpse's thread is stopped: a suspension asked for meanwhile (the reporter's sampler suspends every
	// thread it reads, this one too) is counted, not sent as the signal that stops a running thread, which reached the
	// thread in the middle of this call, a signal handler inside a signal handler
	libsimple_lock_lock(&thread->suspension_gate);
	xthread->suspend_count++;
	libsimple_lock_unlock(&thread->suspension_gate);

	clock_interval_to_deadline(timeout_seconds, NSEC_PER_SEC, &thread->crash_deadline);

	// the process's other threads held, as a corpse's are, each with its registers as it stopped (thread_suspend
	// waits for that): the reporter unwinds every thread, and from a running thread's stale registers its unwinder
	// went round for minutes (measured). They aren't let go: the process dies next.
	task_t xtask = xthread->task;
	thread_t held[256];
	int nheld = 0;
	thread_t other;
	task_lock(xtask);
	queue_iterate(&xtask->threads, other, thread_t, task_threads) {
		if (other != xthread && nheld < 256) {
			thread_reference(other);
			held[nheld++] = other;
		}
	}
	task_unlock(xtask);
	for (int i = 0; i < nheld && !crash_deadline_passed(thread); i++)
		thread_suspend(held[i]);

	int result = 0;
	unsigned int rights_before = crash_task_send_rights(xtask);
	kern_return_t kr = exception_triage_thread(EXC_CRASH, code, EXCEPTION_CODE_MAX, xthread);
	if (kr == KERN_SUCCESS) {
		result = 1;
	} else if (!crash_deadline_passed(thread)) {
		// the corpse's crash information (populate_corpse_crashinfo()), for task_map_corpse_info()
		size_t cap = 4096, used = 0;
		uint8_t* buf = malloc(cap);
		if (buf != NULL) {
			uint64_t threadid = xthread->thread_id;
			int32_t responsible = info->pid;
			struct {
				uint8_t uuid[16];
				uint64_t uniqueid, puniqueid, reserve2, reserve3, reserve4;
			} __attribute__((packed)) uniq = { .uniqueid = info->unique_id, .puniqueid = info->parent_unique_id };
			struct { int64_t sec, usec; } start = { info->start_sec, info->start_usec };
			uint64_t user_stack = 0;
			memcpy(uniq.uuid, info->uuid, 16);
			crash_kc_put(buf, cap, &used, JB_KCDATA_BEGIN_CRASHINFO, NULL, 0, JB_KCDATA_HAS_PADDING);
			crash_kc_item(buf, cap, &used, 0x80E /* EXCEPTION_CODES */, code, sizeof(code));
			crash_kc_item(buf, cap, &used, 0x805 /* PID */, &info->pid, 4);
			crash_kc_item(buf, cap, &used, 0x806 /* PPID */, &info->ppid, 4);
			crash_kc_item(buf, cap, &used, 0x81A /* CRASHED_THREADID */, &threadid, 8);
			crash_kc_item(buf, cap, &used, 0x802 /* BSDINFOWITHUNIQID */, &uniq, sizeof(uniq));
			crash_kc_item(buf, cap, &used, 0x810 /* PROC_CSFLAGS */, &info->cs_flags, 4);
			crash_kc_item(buf, cap, &used, 0x809 /* PROC_NAME */, info->name, sizeof(info->name));
			crash_kc_item(buf, cap, &used, 0x80B /* PROC_STARTTIME */, &start, sizeof(start));
			crash_kc_item(buf, cap, &used, 0x80C /* USERSTACK */, &user_stack, 8);
			crash_kc_item(buf, cap, &used, 0x80D /* ARGSLEN */, &info->argslen, 4);
			crash_kc_item(buf, cap, &used, 0x814 /* PROC_ARGC */, &info->argc, 4);
			crash_kc_item(buf, cap, &used, 0x80F /* PROC_PATH */, info->path, sizeof(info->path));
			crash_kc_item(buf, cap, &used, 0x815 /* PROC_FLAGS */, &info->proc_flags, 4);
			crash_kc_item(buf, cap, &used, 0x812 /* UID */, &info->uid, 4);
			crash_kc_item(buf, cap, &used, 0x813 /* GID */, &info->gid, 4);
			crash_kc_item(buf, cap, &used, 0x816 /* CPUTYPE */, &info->cpu_type, 4);
			crash_kc_item(buf, cap, &used, 0x818 /* RESPONSIBLE_PID */, &responsible, 4);
			crash_kc_put(buf, cap, &used, JB_KCDATA_BUFFER_END, NULL, 0, 0);
			void* old = task->corpse_info;
			task->corpse_info_size = used;
			task->corpse_info = buf;
			free(old);
		}
		// task_deliver_crash_notification()
		mach_exception_data_type_t notify[EXCEPTION_CODE_MAX] = { EXC_CRASH, 0 };
		kr = exception_triage_thread(EXC_CORPSE_NOTIFY, notify, EXCEPTION_CODE_MAX, xthread);
		result = (kr == KERN_SUCCESS) ? 1 : 0;
		// XNU keeps a corpse until the last send right to its task port is gone (task_deliver_crash_notification arms
		// a no-senders request on it): ReportCrash answers once it has handed the crash to ReportCrashService, which
		// reads the corpse after that (measured: let go at the answer, the process was gone under the service, whose
		// unwinder then went round for a minute and more). So the process is held until the rights others took are
		// given back, or the time is up.
		while (result == 1 && !crash_deadline_passed(thread) && crash_task_send_rights(xtask) > rights_before) {
			assert_wait_timeout((event_t) &thread->crash_deadline, THREAD_ABORTSAFE, 100, 1000 * NSEC_PER_USEC);
			thread_block(THREAD_CONTINUE_NULL);
		}
		dtape_log_debug("crash report: pid %d signal %d: EXC_CORPSE_NOTIFY answered %d", info->pid, bsd_signal, kr);
	}
	for (int i = 0; i < nheld; i++)
		thread_deallocate(held[i]);
	if (crash_deadline_passed(thread) && result != 1)
		result = 2;
	thread->crash_deadline = 0;

	libsimple_lock_lock(&thread->suspension_gate);
	xthread->suspend_count--;
	libsimple_lock_unlock(&thread->suspension_gate);
	dtape_mutex_lock(&thread->suspension_mutex);
	thread->processing_signal = false;
	dtape_mutex_unlock(&thread->suspension_mutex);
	return result;
}

extern int ux_exception(int exception, mach_exception_code_t code, mach_exception_subcode_t subcode);
""", "dtape_thread_rpc_timeout(thread_t xthread)")


# duct-tape: mach_port_kobject() (and its _description), which ReportCrashService asks of the crashed thread's port
# before it reports (measured: the call answered KERN_FAILURE, and the service answered ReportCrash with result 5).
# This XNU has them only on MACH_IPC_DEBUG kernels and answers KERN_FAILURE otherwise; a release kernel of today's
# answers the object's type, with the address 0 outside DEVELOPMENT and DEBUG kernels, and so does this now (its
# MACH_IPC_DEBUG code needs IOKit's types, which darlingserver lacks).
MD = DS + "/duct-tape/xnu/osfmk/ipc/mach_debug.c"
edit(MD, """#if !MACH_IPC_DEBUG
kern_return_t
mach_port_kobject_from_user(
	__unused mach_port_t            port,
	__unused mach_port_name_t       name,
	__unused natural_t              *typep,
	__unused mach_vm_address_t      *addrp)
{
	return KERN_FAILURE;
}

kern_return_t
mach_port_kobject_description_from_user(
	__unused mach_port_t            port,
	__unused mach_port_name_t       name,
	__unused natural_t              *typep,
	__unused mach_vm_address_t      *addrp,
	__unused kobject_description_t  des)
{
	return KERN_FAILURE;
}
""", """#if !MACH_IPC_DEBUG
// (juicebox: crash reports) as a release kernel of today's: the type of the right's kernel object, its address 0
// (patch-crash.py)
static kern_return_t
juicebox_port_kobject(mach_port_t task_port, mach_port_name_t name, natural_t *typep, mach_vm_address_t *addrp)
{
	ipc_space_t space = convert_port_to_space_check_type(task_port, NULL, TASK_FLAVOR_READ, FALSE);
	ipc_entry_t entry;
	ipc_port_t port;
	kern_return_t kr;

	if (space == IPC_SPACE_NULL) {
		return KERN_INVALID_ARGUMENT;
	}
	kr = ipc_right_lookup_read(space, name, &entry);
	if (kr != KERN_SUCCESS) {
		ipc_space_release(space);
		return kr;
	}
	/* space is read-locked and active */
	if ((entry->ie_bits & MACH_PORT_TYPE_SEND_RECEIVE) == 0) {
		is_read_unlock(space);
		ipc_space_release(space);
		return KERN_INVALID_RIGHT;
	}
	port = ip_object_to_port(entry->ie_object);
	ip_lock(port);
	is_read_unlock(space);
	if (!ip_active(port)) {
		ip_unlock(port);
		ipc_space_release(space);
		return KERN_INVALID_RIGHT;
	}
	*typep = (natural_t) ip_kotype(port);
	*addrp = 0;
	ip_unlock(port);
	ipc_space_release(space);
	return KERN_SUCCESS;
}

kern_return_t
mach_port_kobject_from_user(
	mach_port_t                     port,
	mach_port_name_t                name,
	natural_t                       *typep,
	mach_vm_address_t               *addrp)
{
	return juicebox_port_kobject(port, name, typep, addrp);
}

kern_return_t
mach_port_kobject_description_from_user(
	mach_port_t                     port,
	mach_port_name_t                name,
	natural_t                       *typep,
	mach_vm_address_t               *addrp,
	kobject_description_t           des)
{
	kern_return_t kr = juicebox_port_kobject(port, name, typep, addrp);
	if (kr == KERN_SUCCESS && des != NULL) {
		des[0] = '\\0';
	}
	return kr;
}
""", "juicebox_port_kobject(mach_port_t")

# the crash information's exit reason (a signal's: OS_REASON_SIGNAL and its number, as XNU's signal exit gives it),
# which the report's "termination" comes from (measured: without it the report had none; the Mac's says
# {"namespace": "SIGNAL", "code": 11, "indicator": "Segmentation fault: 11", ...})
edit(TC, "\t\t\tcrash_kc_item(buf, cap, &used, 0x818 /* RESPONSIBLE_PID */, &responsible, 4);\n",
     "\t\t\tcrash_kc_item(buf, cap, &used, 0x818 /* RESPONSIBLE_PID */, &responsible, 4);\n"
     "\t\t\tstruct {\n\t\t\t\tuint32_t ers_namespace;\n\t\t\t\tuint64_t ers_code;\n\t\t\t\tuint64_t ers_flags;\n"
     "\t\t\t} __attribute__((packed)) reason = { 2 /* OS_REASON_SIGNAL */, (uint64_t) bsd_signal, 0 };\n"
     "\t\t\tcrash_kc_item(buf, cap, &used, 0x1001 /* EXIT_REASON_SNAPSHOT */, &reason, sizeof(reason));\n",
     "0x1001 /* EXIT_REASON_SNAPSHOT */")

# (after the list, so that the text of the list the other scripts' edits end with stays as they left it: an edit
# inside it would make them apply again when install.sh runs a second time)
edit(DS + "/scripts/generate-rpc-wrappers.py", "]\n\nALLOWED_PRIVATE_TYPES = [\n",
     "]\n\n# juicebox: a process about to die of a crash signal (see call.cpp, CrashNotify; patch-crash.py); last, so that\n"
     "# no call's number moves\n"
     "calls.append(('crash_notify', [\n\t('bsd_signal', 'int32_t'),\n\t('thread_state', 'uint64_t'),\n\t('float_state', 'uint64_t'),\n"
     "], [\n\t('result', 'int32_t'),\n]))\n\nALLOWED_PRIVATE_TYPES = [\n",
     "calls.append(('crash_notify', [")
CC = DS + "/src/call.cpp"
edit(CC, "void DarlingServer::Call::Sigprocess::processCall() {\n",
     r"""// (juicebox: crash reports) The calling thread's process is about to die of a crash signal: it is reported as XNU
// reports a corpse (dtape_thread_crash_notify(); patch-crash.py), and the answer comes once the reporter has answered,
// or the time (JUICEBOX_CRASH_REPORTS, seconds; 0 or unset: off) is up. result: 0 nothing told, 1 told, 2 timed out.
// A report that won't come (the time ran out, or the reporter refused it: it throttles) is said in the server's log.
// Never for launchd (Darwin PID 1).
void DarlingServer::Call::CrashNotify::processCall() {
	int code = 0;
	int32_t result = 0;
	auto thread = _thread.lock();
	auto process = thread ? thread->process() : nullptr;
	uint32_t timeout = 0; // (off unless asked for: docs/tracing.md, "Crash reports")
	if (const char* setting = getenv("JUICEBOX_CRASH_REPORTS")) {
		timeout = (uint32_t) strtoul(setting, nullptr, 10);
	}

	// A job that crashes again and again is said, whether reports are on or not (boot-run.sh warns of it; the ones
	// known are disabled: tools/harness/disabled-jobs.py, docs/tracing.md "Jobs disabled in juicebox"): once a name
	// has crashed three times within a minute.
	if (process) {
		std::string crashed = process->executablePath();
		auto slash = crashed.rfind('/');
		if (slash != std::string::npos)
			crashed = crashed.substr(slash + 1);
		static std::mutex crashTimesLock;
		static std::map<std::string, std::deque<time_t>> crashTimes;
		time_t now = time(nullptr);
		size_t count;
		{
			std::unique_lock lock(crashTimesLock);
			auto& times = crashTimes[crashed];
			times.push_back(now);
			while (!times.empty() && times.front() < now - 60)
				times.pop_front();
			count = times.size();
		}
		if (count == 3) {
			callLog.error() << "crash loop: " << crashed << " crashed 3 times within a minute (signal " << _body.bsd_signal
				<< "; docs/tracing.md, \"Jobs disabled in juicebox\")" << callLog.endLog;
		}
	}

	if (!thread || !process) {
		code = -ESRCH;
	} else if (timeout > 0 && process->nsid() != 1) {
		dtape_crashinfo_t info {};
		info.pid = process->nsid();
		auto parent = process->parentProcess();
		info.ppid = parent ? parent->nsid() : 1;
		info.parent_unique_id = parent ? parent->eternalID() : 0;
		info.unique_id = process->eternalID();
		info.uid = process->guestUID();
		info.gid = 20; // (staff; the server keeps no guest GID)
		info.cpu_type = 0x0100000c; // CPU_TYPE_ARM64
		info.proc_flags = process->is64Bit() ? 0x4 : 0; // P_LP64
		auto uuid = process->executableUuid();
		memcpy(info.uuid, uuid.data(), sizeof(info.uuid));
		std::string path = process->executablePath();
		strncpy(info.path, path.c_str(), sizeof(info.path) - 1);
		auto slash = path.rfind('/');
		std::string name = (slash == std::string::npos) ? path : path.substr(slash + 1);
		strncpy(info.name, name.c_str(), sizeof(info.name) - 1);
		// its arguments and start, from Linux
		{
			std::ifstream cmdline("/proc/" + std::to_string(process->id()) + "/cmdline", std::ios::binary);
			std::string args((std::istreambuf_iterator<char>(cmdline)), std::istreambuf_iterator<char>());
			info.argslen = (int32_t) args.size();
			info.argc = (int32_t) std::count(args.begin(), args.end(), '\0');
		}
		{
			std::ifstream stat("/proc/" + std::to_string(process->id()) + "/stat");
			std::string line;
			std::getline(stat, line);
			auto close = line.rfind(')');
			unsigned long long ticks = 0;
			if (close != std::string::npos) {
				std::istringstream fields(line.substr(close + 2));
				std::string field;
				for (int i = 3; i <= 22 && fields >> field; i++) {
					if (i == 22)
						ticks = strtoull(field.c_str(), nullptr, 10);
				}
			}
			std::ifstream procStat("/proc/stat");
			unsigned long long btime = 0;
			for (std::string l; std::getline(procStat, l); ) {
				if (l.rfind("btime ", 0) == 0)
					btime = strtoull(l.c_str() + 6, nullptr, 10);
			}
			long hz = sysconf(_SC_CLK_TCK);
			if (hz > 0) {
				info.start_sec = (int64_t) (btime + ticks / hz);
				info.start_usec = (int64_t) ((ticks % hz) * 1000000 / hz);
			}
		}
		try {
			// the crashed thread's registers, as the reporter reads them (thread_get_state)
			thread->loadStateFromUser(_header.architecture, _body.thread_state, _body.float_state);
			result = dtape_thread_crash_notify(thread->_dtapeThread, _body.bsd_signal, &info, timeout);
			if (result == 2) {
				callLog.error() << "crash report: " << info.name << " (pid " << info.pid << ", signal " << _body.bsd_signal
					<< "): no report, its reporter did not answer in " << timeout << " s" << callLog.endLog;
			} else if (result == 0) {
				callLog.error() << "crash report: " << info.name << " (pid " << info.pid << ", signal " << _body.bsd_signal
					<< "): no report, no reporter took it (none set, or ReportCrash refused it: it throttles)" << callLog.endLog;
			}
		} catch (std::system_error e) {
			code = -e.code().value(); // (as Sigprocess: the process went meanwhile)
		}
	}

	_sendReply(code, result);
};

void DarlingServer::Call::Sigprocess::processCall() {
""", "void DarlingServer::Call::CrashNotify::processCall() {")
for inc in ("#include <fstream>\n", "#include <sstream>\n", "#include <algorithm>\n", "#include <iterator>\n",
            "#include <mutex>\n", "#include <ctime>\n"):
    edit(CC, "#include <deque>\n", "#include <deque>\n" + inc, inc) # (after patch-tracing.py's <deque>, not inside its edit)

# the path the process sees (the server keeps the host's: measured, the report said "/root/*/crasher")
edit(CC, "\t\tstd::string path = process->executablePath();\n",
     "\t\tstd::string path = process->executablePath();\n"
     "\t\tstd::string vchroot = process->vchrootPath(); // (as the process sees it: inside its root)\n"
     "\t\tif (!vchroot.empty() && path.size() > vchroot.size() && path.compare(0, vchroot.size(), vchroot) == 0 && path[vchroot.size()] == '/')\n"
     "\t\t\tpath = path.substr(vchroot.size());\n",
     "std::string vchroot = process->vchrootPath(); // (as the process sees it")

# the emulation: a crash signal's default action is preceded by the call
SX = D + "/src/external/xnu/darling/src/libsystem_kernel/emulation/src/linux_premigration/signal/sigexc.c"
edit(SX, "\t\t\t\tkern_printf(\"sigexc: emulating default signal effects\\n\");\n",
     "\t\t\t\tkern_printf(\"sigexc: emulating default signal effects\\n\");\n"
     "\t\t\t\t// (juicebox: crash reports) a crash signal (SA_CORE) is reported first, as XNU reports a corpse\n"
     "\t\t\t\t// (darlingserver CrashNotify; patch-crash.py)\n"
     "\t\t\t\tif (bsd_signum == SIGQUIT || bsd_signum == SIGILL || bsd_signum == SIGTRAP || bsd_signum == SIGABRT\n"
     "\t\t\t\t\t\t|| bsd_signum == SIGEMT || bsd_signum == SIGFPE || bsd_signum == SIGBUS || bsd_signum == SIGSEGV\n"
     "\t\t\t\t\t\t|| bsd_signum == SIGSYS)\n"
     "\t\t\t\t{\n\t\t\t\t\tint32_t reported = 0;\n"
     "\t\t\t\t\tdserver_rpc_crash_notify(bsd_signum, (uint64_t) (uintptr_t) &tstate, (uint64_t) (uintptr_t) &fstate, &reported);\n"
     "\t\t\t\t}\n",
     "dserver_rpc_crash_notify(")

# 4. Thread names, as the report shows them: a thread's name is its Linux name (comm), which pthread_setname_np sets.
#    A thread no one named had Linux's: "mldr" (the loader every process is), or its creator's name, where macOS gives
#    none (measured: the report's crashed thread was "mldr"; the Mac's has no name, only its queue). A new thread now
#    starts as "mldr", and "mldr" reads as no name.
edit(DS + "/src/thread.cpp", "\tstd::strncpy(name, comm.c_str(), nameSize - 1);\n\tname[nameSize - 1] = '\\0';\n",
     "\tif (comm == \"mldr\") {\n\t\tcomm.clear(); // (juicebox: thread names) no one named it (patch-crash.py)\n\t}\n"
     "\tstd::strncpy(name, comm.c_str(), nameSize - 1);\n\tname[nameSize - 1] = '\\0';\n",
     "(juicebox: thread names) no one named it")
PI = D + "/src/external/xnu/darling/src/libsystem_kernel/emulation/src/xnu_syscall/bsd/impl/misc/proc_info.c"
edit(PI, "\t\tif (length > 0 && info->pth_name[length-1] == '\\n')\n\t\t\tinfo->pth_name[length-1] = 0;\n",
     "\t\tif (length > 0 && info->pth_name[length-1] == '\\n')\n\t\t\tinfo->pth_name[length-1] = 0;\n"
     "\t\t// (juicebox: thread names) Linux's name for a thread no one named (patch-crash.py)\n"
     "\t\tif (strcmp(info->pth_name, \"mldr\") == 0)\n\t\t\tinfo->pth_name[0] = 0;\n",
     "(juicebox: thread names) Linux's name for a thread no one named")
edit(SX, "void sigexc_thread_setup(void)\n{\n",
     "void sigexc_thread_setup(void)\n{\n"
     "\t// (juicebox: thread names) a new thread has no name, as on macOS, not its creator's (patch-crash.py)\n"
     "\tLINUX_SYSCALL(__NR_prctl, 15 /* PR_SET_NAME */, \"mldr\", 0UL, 0UL, 0UL);\n",
     "(juicebox: thread names) a new thread has no name")

# applehost's way to the emulation's set_thread_handles (a function of its own, exported as the applehost interface
# is), with which it registers the main thread's handles as Apple's libpthread has them: its dispatch queue's slot,
# from which the report names the crashed thread's queue ("com.apple.main-thread" on a Mac; the emulation had
# registered the kernel side's own pthread, whose slot is always empty)
BR = D + "/src/external/xnu/darling/src/libsystem_kernel/emulation/src/xnu_syscall/bsd/impl/bsdthread/bsdthread_register.c"
edit(BR, "#ifndef VARIANT_DYLD\nextern bool darling_foreign_libsystem(void);\n#endif\n",
     "// (juicebox: thread names) applehost's: a thread's handles as its program's libpthread has them (patch-crash.py)\n"
     "__attribute__((visibility(\"default\")))\nvoid __darling_set_thread_handles(uintptr_t pthread_handle)\n{\n"
     "\tset_thread_handles(pthread_handle);\n}\n\n"
     "#ifndef VARIANT_DYLD\nextern bool darling_foreign_libsystem(void);\n#endif\n",
     "void __darling_set_thread_handles(uintptr_t pthread_handle)")

# 5. ARM_THREAD_STATE, the unified flavor (MACHINE_THREAD_STATE), is a header (flavor, count) and then the state, in
#    XNU's machine_thread_get_state() and _set_state(); darlingserver took and gave the bare 64-bit state, so a reader
#    that skips the header saw every register one along (measured: the report's pc was cpsr's value, its sp the pc).
edit(TC,
     "\t\t\t\t// Unified thread state: auto-select 64-bit for ARM64 tasks\n"
     "\t\t\t\tarm_thread_state64_t* s64 = (arm_thread_state64_t*) state;\n"
     "\t\t\t\tif (state_count < ARM_THREAD_STATE64_COUNT)\n\t\t\t\t\treturn KERN_INVALID_ARGUMENT;\n\n"
     "\t\t\t\tmemcpy(&user_state->thread_state.ts_64, s64, sizeof(*s64));\n\t\t\t\treturn KERN_SUCCESS;\n",
     "\t\t\t\t// Unified thread state: its header, then the 64-bit state (XNU's machine_thread_set_state)\n"
     "\t\t\t\t// (juicebox: crash reports; it was read as the bare state: patch-crash.py)\n"
     "\t\t\t\tconst arm_unified_thread_state_t* unified = (const arm_unified_thread_state_t*) state;\n"
     "\t\t\t\tif (state_count < ARM_UNIFIED_THREAD_STATE_COUNT || unified->ash.flavor != ARM_THREAD_STATE64\n"
     "\t\t\t\t\t\t|| unified->ash.count != ARM_THREAD_STATE64_COUNT)\n\t\t\t\t\treturn KERN_INVALID_ARGUMENT;\n\n"
     "\t\t\t\tmemcpy(&user_state->thread_state.ts_64, &unified->ts_64, sizeof(unified->ts_64));\n\t\t\t\treturn KERN_SUCCESS;\n",
     "its header, then the 64-bit state (XNU's machine_thread_set_state)")
edit(TC,
     "\t\t\t\t// Unified thread state: return 64-bit for ARM64 tasks\n"
     "\t\t\t\tarm_thread_state64_t* s = (arm_thread_state64_t*) state;\n"
     "\t\t\t\tif (*state_count < ARM_THREAD_STATE64_COUNT)\n\t\t\t\t\treturn KERN_INVALID_ARGUMENT;\n\n"
     "\t\t\t\t*state_count = ARM_THREAD_STATE64_COUNT;\n"
     "\t\t\t\tmemcpy(s, &user_state->thread_state.ts_64, sizeof(*s));\n",
     "\t\t\t\t// Unified thread state: its header, then the 64-bit state (XNU's machine_thread_get_state)\n"
     "\t\t\t\t// (juicebox: crash reports; it was given as the bare state: patch-crash.py)\n"
     "\t\t\t\tarm_unified_thread_state_t* unified = (arm_unified_thread_state_t*) state;\n"
     "\t\t\t\tif (*state_count < ARM_UNIFIED_THREAD_STATE_COUNT)\n\t\t\t\t\treturn KERN_INVALID_ARGUMENT;\n\n"
     "\t\t\t\tunified->ash.flavor = ARM_THREAD_STATE64;\n\t\t\t\tunified->ash.count = ARM_THREAD_STATE64_COUNT;\n"
     "\t\t\t\t*state_count = ARM_UNIFIED_THREAD_STATE_COUNT;\n"
     "\t\t\t\tmemcpy(&unified->ts_64, &user_state->thread_state.ts_64, sizeof(unified->ts_64));\n",
     "its header, then the 64-bit state (XNU's machine_thread_get_state)")

# 6. ARM_EXCEPTION_STATE64 (far, esr): the fault's address and syndrome, which the report shows with the crashed
#    thread's registers (the Mac's: "esr": "(Data Abort) byte write Translation fault", "far": 16); here the call was
#    refused ("thread_get_state(EXCEPTION) returned 0x4" in the report's notes). The emulation sends them with the
#    signal, as it does x86's (Linux's fault_address, and the esr_context record of the signal frame), and
#    thread_get_state answers them for the frame's thread.
edit(SX, "\t\texception_err = ctxt->uc_mcontext.gregs.err;\n\t}\n#endif\n",
     "\t\texception_err = ctxt->uc_mcontext.gregs.err;\n\t}\n"
     "#elif defined(__aarch64__) || defined(__arm64__)\n"
     "\t// (juicebox: crash reports) the fault's address and syndrome (Linux's esr_context record), as XNU's\n"
     "\t// ARM_EXCEPTION_STATE64 (patch-crash.py)\n"
     "\tif (is_thread_fault(linux_signum, info) && ctxt != NULL)\n\t{\n"
     "\t\thas_exception_state = true;\n"
     "\t\texception_fault_address = ctxt->uc_mcontext.gregs.fault_address;\n"
     "\t\tconst unsigned char* record = (const unsigned char*) ctxt->uc_mcontext.__reserved;\n"
     "\t\tfor (unsigned int at = 0; at + 16 <= sizeof(ctxt->uc_mcontext.__reserved); )\n\t\t{\n"
     "\t\t\tuint32_t magic = *(const uint32_t*) (record + at), size = *(const uint32_t*) (record + at + 4);\n"
     "\t\t\tif (magic == 0 || size < 8)\n\t\t\t\tbreak;\n"
     "\t\t\tif (magic == 0x45535201 /* ESR_MAGIC */ && size >= 16)\n\t\t\t{\n"
     "\t\t\t\texception_err = (uint32_t) *(const uint64_t*) (record + at + 8);\n\t\t\t\tbreak;\n\t\t\t}\n"
     "\t\t\tat += size;\n\t\t}\n\t}\n#endif\n",
     "ARM_EXCEPTION_STATE64 (patch-crash.py)")
edit(TC, "\t\t\tcase ARM_DEBUG_STATE64:\n\t\t\t{\n\t\t\t\tif (*state_count < ARM_DEBUG_STATE64_COUNT)\n",
     "\t\t\tcase ARM_EXCEPTION_STATE64:\n\t\t\t{\n"
     "\t\t\t\t// (juicebox: crash reports) the fault of the thread's signal frame, as for x86_EXCEPTION_STATE64\n"
     "\t\t\t\tif (*state_count < ARM_EXCEPTION_STATE64_COUNT)\n\t\t\t\t\treturn KERN_INVALID_ARGUMENT;\n"
     "\t\t\t\tthread_lock(thread);\n"
     "\t\t\t\tdtape_thread_user_state_t* current = LIST_FIRST(&dthread->user_states);\n"
     "\t\t\t\tbool has_exception_state = current->has_exception_state;\n"
     "\t\t\t\tdtape_exception_state_t exception_state = current->exception_state;\n"
     "\t\t\t\tthread_unlock(thread);\n"
     "\t\t\t\tif (!has_exception_state)\n\t\t\t\t\treturn KERN_INVALID_ARGUMENT;\n"
     "\t\t\t\t// { far, esr, exception }\n"
     "\t\t\t\tuint64_t far = exception_state.fault_address;\n\t\t\t\tuint32_t esr = exception_state.err, exception = 0;\n"
     "\t\t\t\tmemcpy((char*) state, &far, 8);\n\t\t\t\tmemcpy((char*) state + 8, &esr, 4);\n\t\t\t\tmemcpy((char*) state + 12, &exception, 4);\n"
     "\t\t\t\t*state_count = ARM_EXCEPTION_STATE64_COUNT;\n\t\t\t\treturn KERN_SUCCESS;\n\t\t\t}\n"
     "\t\t\tcase ARM_DEBUG_STATE64:\n\t\t\t{\n\t\t\t\tif (*state_count < ARM_DEBUG_STATE64_COUNT)\n",
     "the fault of the thread's signal frame, as for x86_EXCEPTION_STATE64")
# and ARM_PAGEIN_STATE, the error of a page-in that failed (XNU's thread->t_pagein_error): there are none here, so 0;
# the report asked for it and noted the refusal
edit(TC, "\t\t\tcase ARM_EXCEPTION_STATE64:\n\t\t\t{\n\t\t\t\t// (juicebox: crash reports) the fault of the thread's signal frame",
     "\t\t\tcase ARM_PAGEIN_STATE:\n\t\t\t{\n"
     "\t\t\t\t// (juicebox: crash reports) no page-in fails here (XNU: the thread's t_pagein_error)\n"
     "\t\t\t\tif (*state_count < ARM_PAGEIN_STATE_COUNT)\n\t\t\t\t\treturn KERN_INVALID_ARGUMENT;\n"
     "\t\t\t\tmemset(state, 0, ARM_PAGEIN_STATE_COUNT * sizeof(uint32_t));\n"
     "\t\t\t\t*state_count = ARM_PAGEIN_STATE_COUNT;\n\t\t\t\treturn KERN_SUCCESS;\n\t\t\t}\n"
     "\t\t\tcase ARM_EXCEPTION_STATE64:\n\t\t\t{\n\t\t\t\t// (juicebox: crash reports) the fault of the thread's signal frame",
     "no page-in fails here (XNU: the thread's t_pagein_error)")

# 7. EXCEPTION_STATE_IDENTITY_PROTECTED (5, today's XNU), which CoreSymbolication asks for when ReportCrashService
#    reads a crashed process (thread_set_exception_ports for EXC_BAD_ACCESS, behavior 0x80000005): this XNU refused
#    it as KERN_INVALID_ARGUMENT ("failure while allocating exception port: (os/kern) invalid argument"), and the
#    service went on a way that took minutes of a processor for a big process (measured: ten of them at once, each
#    a minute or more, every other process slowed down). Set now, as XNU sets it; delivering it would need a
#    message this XNU lacks (mach_exception_raise_state_identity_protected), so an exception that comes to such a
#    handler goes on to the next one, as if none were there. (CoreSymbolication's own threads read other processes
#    by system calls here, which do not fault.)
ET = DS + "/duct-tape/xnu/osfmk/mach/exception_types.h"
edit(ET, "#define EXCEPTION_IDENTITY_PROTECTED   4\n",
     "#define EXCEPTION_IDENTITY_PROTECTED   4\n"
     "// (juicebox: crash reports) as xnu://12377 osfmk/mach/exception_types.h (patch-crash.py)\n"
     "#define EXCEPTION_STATE_IDENTITY_PROTECTED 5\n", "#define EXCEPTION_STATE_IDENTITY_PROTECTED 5")
IT = DS + "/duct-tape/xnu/osfmk/kern/ipc_tt.c"
# (in each of the four switches on a behavior)
patchedit.edit(IT, "\t\tcase EXCEPTION_IDENTITY_PROTECTED: // xnu://10002.1.13\n",
               "\t\tcase EXCEPTION_IDENTITY_PROTECTED: // xnu://10002.1.13\n"
               "\t\tcase EXCEPTION_STATE_IDENTITY_PROTECTED: // (juicebox: crash reports; patch-crash.py)\n",
               marker="case EXCEPTION_STATE_IDENTITY_PROTECTED:", count=4)
EX = DS + "/duct-tape/xnu/osfmk/kern/exception.c"
edit(EX, "\tdefault:\n\t\tpanic(\"bad exception behavior!\");\n",
     "\t// (juicebox: crash reports) set, not delivered: no message for it here (patch-crash.py)\n"
     "\tcase EXCEPTION_STATE_IDENTITY_PROTECTED:\n\t\tkr = KERN_FAILURE;\n\t\tgoto out_release_right;\n\n"
     "\tdefault:\n\t\tpanic(\"bad exception behavior!\");\n",
     "set, not delivered: no message for it here")

# exception_deliver(), identity-protected: a task whose identity token can't be made (one dying while it is held for its
# crash report: its process killed meanwhile) failed an assert, which ends darlingserver; now the delivery fails, as
# for a handler that isn't there.
edit(EX, "\t\t/* task_token now represents a task, or corpse */\n\t\tassert(kr == KERN_SUCCESS);\n",
     "\t\t/* task_token now represents a task, or corpse */\n"
     "\t\tif (kr != KERN_SUCCESS) { // (juicebox: crash reports; was an assert, which ended the server: patch-crash.py)\n"
     "\t\t\tkr = KERN_FAILURE;\n\t\t\tgoto out_release_right;\n\t\t}\n",
     "(juicebox: crash reports; was an assert, which ended the server")

# mach_msg_rpc_from_kernel(): the kernel's wait for a reply (an exception handler's, here the crash reporter's) takes
# the thread's crash-report deadline as its receive timeout (dtape_thread_rpc_timeout(); 0, none, for every other
# wait), and a reply that doesn't come in time ends the call with MACH_RCV_TIMED_OUT
MIG = DS + "/duct-tape/xnu/osfmk/kern/ipc_mig.c"
edit(MIG, "\t\tmqueue = &reply->ip_messages;\n\t\tipc_mqueue_receive(mqueue,\n\t\t    MACH_MSG_OPTION_NONE,\n"
     "\t\t    MACH_MSG_SIZE_MAX,\n\t\t    MACH_MSG_TIMEOUT_NONE,\n",
     "\t\tmqueue = &reply->ip_messages;\n"
     "\t\textern mach_msg_timeout_t dtape_thread_rpc_timeout(thread_t thread); // (juicebox: crash reports)\n"
     "\t\tmach_msg_timeout_t rpc_timeout = dtape_thread_rpc_timeout(self);\n"
     "\t\tipc_mqueue_receive(mqueue,\n\t\t    rpc_timeout ? MACH_RCV_TIMEOUT : MACH_MSG_OPTION_NONE,\n"
     "\t\t    MACH_MSG_SIZE_MAX,\n\t\t    rpc_timeout ? rpc_timeout : MACH_MSG_TIMEOUT_NONE,\n",
     "dtape_thread_rpc_timeout(self);")
edit(MIG, "\t\tif (mr == MACH_MSG_SUCCESS) {\n\t\t\tbreak;\n\t\t}\n\n\t\tassert(mr == MACH_RCV_INTERRUPTED);\n",
     "\t\tif (mr == MACH_MSG_SUCCESS) {\n\t\t\tbreak;\n\t\t}\n\n"
     "\t\tif (mr == MACH_RCV_TIMED_OUT) { // (juicebox: crash reports) the deadline passed\n"
     "\t\t\tipc_port_dealloc_reply(reply);\n\t\t\tself->ith_rpc_reply = IP_NULL;\n\t\t\treturn mr;\n\t\t}\n\n"
     "\t\tassert(mr == MACH_RCV_INTERRUPTED);\n",
     "if (mr == MACH_RCV_TIMED_OUT) { // (juicebox: crash reports)")

# dtape_thread_sigexc_exit(): an interrupt's exit with no signal frame of its own left would take the thread's default
# state, which isn't the heap's: free() ended darlingserver (measured, with crash reports on: three times in about
# sixty boots, in InterruptExit). Such an exit is said in the server's log, naming the process, and left alone.
edit(TC, "\tthread_lock(&thread->xnu_thread);\n\tuser_state = LIST_FIRST(&thread->user_states);\n\tLIST_REMOVE(user_state, link);\n"
     "\tthread_unlock(&thread->xnu_thread);\n\n\tfree(user_state);\n",
     "\tthread_lock(&thread->xnu_thread);\n\tuser_state = LIST_FIRST(&thread->user_states);\n"
     "\tif (user_state == NULL || user_state == &thread->default_state) {\n"
     "\t\t// (juicebox: crash reports; patch-crash.py) no signal frame to leave: an exit without its enter\n"
     "\t\tthread_unlock(&thread->xnu_thread);\n"
     "\t\tdtape_log_error(\"interrupt exit with no signal frame: thread %llu of pid %d (left alone)\",\n"
     "\t\t\t(unsigned long long) thread->xnu_thread.thread_id, dtape_task_for_thread(thread)->saved_pid);\n"
     "\t\treturn;\n\t}\n"
     "\tLIST_REMOVE(user_state, link);\n\tthread_unlock(&thread->xnu_thread);\n\n\tfree(user_state);\n",
     "interrupt exit with no signal frame")

# A dying thread is neither stopped nor started again: its suspension (dtape_thread_hold(): a signal to a thread whose
# process is gone) and a release's resume of its park (a microthread the death has already let run to its end) are
# skipped, as XNU's thread_suspend answers a terminated thread. ReportCrashService suspends and resumes every thread
# of a crashed process while it reads it, and the process may die meanwhile: darlingserver then died now and then
# (with crash reports on only, about one boot in twelve, of a frame from no stack, a kernel thread "returning" from
# its termination, or a free() of what wasn't the heap's).
edit(TC, "\tdtape_log_debug(\"sigexc: thread_hold(%p)\\n\", xthread);\n",
     "\tdtape_log_debug(\"sigexc: thread_hold(%p)\\n\", xthread);\n"
     "\tif (thread->suspension_dying) // (juicebox: crash reports) a dying thread isn't stopped (patch-crash.py)\n"
     "\t\treturn false;\n",
     "(juicebox: crash reports) a dying thread isn't stopped")
edit(TC, "\tif (--xthread->suspend_count == 0 && thread->parked_suspended) {\n\t\tdtape_hooks->thread_resume(thread->context);\n",
     "\t// (juicebox: crash reports) a dying thread's park was ended by its death, not resumed again (patch-crash.py)\n"
     "\tif (--xthread->suspend_count == 0 && thread->parked_suspended && !thread->suspension_dying) {\n"
     "\t\tdtape_hooks->thread_resume(thread->context);\n",
     "a dying thread's park was ended by its death")

# thread_terminate(): its hook ends only darlingserver's own kernel threads, and threw for a process's thread, which
# ended darlingserver ("terminate() called on non-kernel thread", measured with crash reports on: CoreSymbolication's
# thread in ReportCrashService ends itself so). A thread ending itself never returns, as on XNU: it waits in the call
# until its process ends. Another process's thread isn't ended: for one held for its crash report, which dies next
# anyway, that is a success; otherwise KERN_NOT_SUPPORTED. Either is said in the server's log.
edit(TC, "kern_return_t thread_terminate(thread_t xthread) {\n\tdtape_thread_t* thread = dtape_thread_for_xnu_thread(xthread);\n"
     "\tdtape_hooks->thread_terminate(thread->context);\n\treturn KERN_SUCCESS;\n};\n",
     "kern_return_t thread_terminate(thread_t xthread) {\n\tdtape_thread_t* thread = dtape_thread_for_xnu_thread(xthread);\n"
     "\tif (xthread->task != kernel_task && xthread == current_thread()) {\n"
     "\t\t// (juicebox: crash reports; patch-crash.py) a thread ending itself: XNU's call never returns, and the\n"
     "\t\t// thread runs no more. Here it waits in this call until its process ends (an interrupt's handling goes on\n"
     "\t\t// meanwhile, as for any long wait); the Linux thread can only be ended from inside itself.\n"
     "\t\tdtape_log_debug(\"thread_terminate of the calling thread %llu: it waits for its process's end\",\n"
     "\t\t\t(unsigned long long) xthread->thread_id);\n"
     "\t\twhile (!thread->suspension_dying) {\n"
     "\t\t\tassert_wait((event_t) &thread->suspension_dying, THREAD_INTERRUPTIBLE);\n"
     "\t\t\tthread_block(THREAD_CONTINUE_NULL);\n\t\t}\n"
     "\t\treturn KERN_TERMINATED;\n\t}\n"
     "\tif (xthread->task != kernel_task) {\n"
     "\t\t// (juicebox: crash reports; patch-crash.py) the hook ends kernel threads only, and threw for this one\n"
     "\t\tbool held = thread->crash_deadline != 0;\n"
     "\t\tdtape_log_error(\"thread_terminate of thread %llu of pid %d: %s\", (unsigned long long) xthread->thread_id,\n"
     "\t\t\tdtape_task_for_thread(thread)->saved_pid, held ? \"held for its crash report, it dies next\" : \"not supported\");\n"
     "\t\treturn held ? KERN_SUCCESS : KERN_NOT_SUPPORTED;\n\t}\n"
     "\tdtape_hooks->thread_terminate(thread->context);\n\treturn KERN_SUCCESS;\n};\n",
     "the hook ends kernel threads only, and threw for this one")

print("patch-crash.py: applied")
