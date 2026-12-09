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

D = sys.argv[1]


def edit(path, old, new, marker):
    s = open(path).read()
    if marker in s:
        return
    assert s.count(old) == 1, (path, old[:60])
    s = s.replace(old, new, 1)
    open(path, "w").write(s)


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
print("patch-crash.py: applied")
