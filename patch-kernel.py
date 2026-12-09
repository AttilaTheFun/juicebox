#!/usr/bin/env python3
# Darling's XNU emulation (libsystem_kernel) for applehost (applehost.c):
#  - every signal handler the emulation gives Linux enters and leaves through a hook, and so does its call of the
#    program's own handler (applehost switches the thread register there). With no hook set nothing changes.
#  - __darling_applehost_interface(): the system call and Mach trap tables, the registered thread entry points, the
#    hooks, and a flag that says the program's libSystem is Apple's (what x86Sim calls a foreign libSystem).
#   patch-kernel.py <emulation/src>
import sys

src = sys.argv[1]
HOOKS = """
// applehost (dyld): the thread register (TPIDR_EL0) holds the Darwin TSD base while Apple's own code runs and Linux's
// thread pointer while this emulation does. A signal can arrive in either: a handler of the emulation switches to
// Linux's on entry (the hook answers what to put back on exit), and to Darwin's around the program's own handler.
extern void* (*__darling_signal_enter_hook)(int, void*, void*);
extern void (*__darling_signal_exit_hook)(void*);
extern void* (*__darling_app_handler_enter_hook)(void);
extern void (*__darling_app_handler_exit_hook)(void*);
"""

def wrap(s, definition, name, args, static=False):
    assert definition in s, definition
    inner = definition.replace(name + "(", name + "_inner(", 1)
    if not inner.startswith("static "):
        inner = "static " + inner
    s = s.replace(definition, inner, 1)
    s += """
%svoid %s(int signum, struct linux_siginfo* info, %s ctxt)
{
	void* token = __darling_signal_enter_hook ? __darling_signal_enter_hook(signum, info, (void*) ctxt) : 0;
	%s_inner(signum, info, ctxt);
	if (__darling_signal_exit_hook)
		__darling_signal_exit_hook(token);
}
""" % ("static " if static else "", name, args, name)
    return s

p = src + "/conversion/signal/sigaction.c"
s = open(p).read()
if "__darling_signal_enter_hook" not in s:
    decl = "void handler_linux_to_bsd(int linux_signum, struct linux_siginfo *info, void *ctxt);"
    assert decl in s
    s = s.replace(decl, HOOKS.replace("extern ", "") .replace("(void);", "(void) = 0;").replace("(void*);", "(void*) = 0;") + decl, 1)
    call = "	handler(bsd_signum, info ? &binfo : NULL, (lc != NULL) ? &bc : NULL);"
    assert call in s
    s = s.replace(call, """	{
		void* token = __darling_app_handler_enter_hook ? __darling_app_handler_enter_hook() : 0;
	""" + call + """
		if (__darling_app_handler_exit_hook)
			__darling_app_handler_exit_hook(token);
	}""", 1)
    s = wrap(s, "void handler_linux_to_bsd(int linux_signum, struct linux_siginfo* info, void* ctxt)\n{", "handler_linux_to_bsd", "void*")
    open(p, "w").write(s)

p = src + "/xnu_syscall/bsd/impl/signal/sigaction.c"
s = open(p).read()
if "__darling_signal_enter_hook" not in s:
    s = wrap(s, "static void handler_linux_to_bsd_wrapper(int linux_signum, struct linux_siginfo* info, void* ctxt) {", "handler_linux_to_bsd_wrapper", "void*", static=True)
    first = "static void handler_linux_to_bsd_wrapper(int linux_signum, struct linux_siginfo* info, void* ctxt);"
    assert first in s
    s = s.replace(first, HOOKS + first, 1)
    open(p, "w").write(s)

p = src + "/linux_premigration/signal/sigexc.c"
s = open(p).read()
if "__darling_signal_enter_hook" not in s:
    s = wrap(s, "void sigrt_handler(int signum, struct linux_siginfo* info, struct linux_ucontext* ctxt)\n{", "sigrt_handler", "struct linux_ucontext*")
    s = wrap(s, "void sigexc_handler(int linux_signum, struct linux_siginfo* info, struct linux_ucontext* ctxt)\n{", "sigexc_handler", "struct linux_ucontext*")
    first = "void sigrt_handler(int signum, struct linux_siginfo* info, struct linux_ucontext* ctxt);"
    assert first in s
    s = s.replace(first, HOOKS + first, 1)
    open(p, "w").write(s)

for name in ("/conversion/signal/sigaction.c", "/xnu_syscall/bsd/impl/signal/sigaction.c", "/linux_premigration/signal/sigexc.c", "/xnu_syscall/bsd/bsd_syscall_table.c"):
    t = open(src + name).read()
    u = t.replace("(*__darling_signal_enter_hook)(void)", "(*__darling_signal_enter_hook)(int, void*, void*)")
    u = u.replace("__darling_signal_enter_hook() : 0", "__darling_signal_enter_hook(signum, info, (void*) ctxt) : 0")
    u = u.replace("void* (**signal_enter)(void);", "void* (**signal_enter)(int, void*, void*);")
    if u != t:
        open(src + name, "w").write(u)

# a new thread, first thing: applehost gives it the kernel side's TSD before the emulation writes anything to "its TSD"
# (which, until then, is the TSD of Apple's libpthread's thread: what was stored there Apple's libpthread freed at exit)
p = src + "/xnu_syscall/bsd/impl/bsdthread/bsdthread_register.c"
s = open(p).read()
if "__darling_thread_adopt_hook" not in s:
    old = """void pthread_entry_point_wrapper(void* self, int thread_port, void* funptr,
		void* funarg, unsigned long stack_addr, unsigned int flags)
{
	sigexc_thread_setup();"""
    assert old in s
    s = s.replace(old, """void (*__darling_thread_adopt_hook)(void* self, int workqueue) = 0;

void pthread_entry_point_wrapper(void* self, int thread_port, void* funptr,
		void* funarg, unsigned long stack_addr, unsigned int flags)
{
	if (__darling_thread_adopt_hook)
		__darling_thread_adopt_hook(self, 0);
	sigexc_thread_setup();""", 1)
    old = """void wqueue_entry_point_wrapper(void* self, int thread_port, void* stackaddr,
		void* item, int reuse, int nevents)
{
	uintptr_t sp;

	sigexc_thread_setup();"""
    assert old in s
    s = s.replace(old, """void wqueue_entry_point_wrapper(void* self, int thread_port, void* stackaddr,
		void* item, int reuse, int nevents)
{
	uintptr_t sp;

	if (__darling_thread_adopt_hook)
		__darling_thread_adopt_hook(self, 1);
	sigexc_thread_setup();""", 1)
    open(p, "w").write(s)

# (and that first thing is where mldr's new thread has "the kernel" set its TSD base: before it checks in with
# darlingserver and asks for its port, which already keep things per thread)
for name, workqueue in (("bsdthread_create.c", 0), ("workq_kernreturn.c", 1)):
    p = src + "/xnu_syscall/bsd/impl/bsdthread/" + name
    s = open(p).read()
    if "applehost_set_tsd_base" not in s:
        old = "static const struct darling_thread_create_callbacks callbacks = {"
        assert old in s
        s = s.replace(old, """extern void (*__darling_thread_adopt_hook)(void* self, int workqueue);

// the TSD base "the kernel" gives a new thread: Darling's libpthread's, or, for applehost, the kernel side's own
static void applehost_set_tsd_base(void* base, int unused)
{
	sys_thread_set_tsd_base(base, unused);
	if (__darling_thread_adopt_hook)
		__darling_thread_adopt_hook(base, %d | 2);
}

""" % workqueue + old, 1)
        old = "	.thread_set_tsd_base = &sys_thread_set_tsd_base,"
        assert old in s
        s = s.replace(old, "	.thread_set_tsd_base = &applehost_set_tsd_base,", 1)
        open(p, "w").write(s)

p = src + "/xnu_syscall/bsd/bsd_syscall_table.c"
s = open(p).read()
if "thread_adopt" not in s and "__darling_applehost_interface" in s:
    s = s.replace("	bool* apple_userland;\n};", "	bool* apple_userland;\n	void (**thread_adopt)(void*, int);\n};", 1)
    s = s.replace("		&darling_apple_userland,\n	};", "		&darling_apple_userland,\n		&__darling_thread_adopt_hook,\n	};", 1)
    s = s.replace("extern bool darling_apple_userland;\n", "extern bool darling_apple_userland;\nextern void (*__darling_thread_adopt_hook)(void*, int);\n", 1)
    open(p, "w").write(s)

# The red zone. Darwin's arm64 and x86-64 ABIs let a function use the 128 bytes below its stack pointer, and XNU puts
# a signal's frame below them. Linux puts it right at the stack pointer: a signal whose handler runs on the
# interrupted stack overwrites whatever a leaf function kept there (seen as strings cut short and stray crashes in
# Apple's launchd). So every handler the emulation installs starts on the alternate stack, where Linux's frame
# harms nothing; sigexc_run_app_handler() already moves a handler that did not ask for the alternate stack back to
# the interrupted one, below the red zone. (Until now only the fault signals did that.)
p = src + "/linux_premigration/signal/sigexc.c"
s = open(p).read()
if "red zone: always the alternate stack" not in s:
    old = """	if (onstack)
		sa.sa_flags |= LINUX_SA_ONSTACK;
	sa.sa_restorer = sig_restorer;"""
    assert old in s
    s = s.replace(old, """	if (onstack || SIGEXC_RED_ZONE != 0) // red zone: always the alternate stack
		sa.sa_flags |= LINUX_SA_ONSTACK;
	sa.sa_restorer = sig_restorer;""", 1)
    open(p, "w").write(s)
p = src + "/xnu_syscall/bsd/impl/signal/sigaction.c"
s = open(p).read()
if "red zone: always the alternate stack" not in s:
    old = "		sa.sa_flags = sigflags_bsd_to_linux(nsa->sa_flags) | LINUX_SA_RESTORER;"
    n = s.count(old)
    assert n >= 1
    s = s.replace(old, """		sa.sa_flags = sigflags_bsd_to_linux(nsa->sa_flags) | LINUX_SA_RESTORER;
#if defined(__x86_64__) || defined(__aarch64__) || defined(__arm64__)
		sa.sa_flags |= LINUX_SA_ONSTACK; // red zone: always the alternate stack
#endif""")
    open(p, "w").write(s)

p = src + "/other/mach/lkm.c"
s = open(p).read()
if "darling_apple_userland" not in s:
    old = "	return darling_x86sim_arm64 || (_libkernel_functions != NULL && !darling_libkernel_functions_present());"
    assert old in s
    s = s.replace(old, "	return darling_x86sim_arm64 || darling_apple_userland || (_libkernel_functions != NULL && !darling_libkernel_functions_present());", 1)
    old = "// True when libSystem is not Darling's (e.g. an iOS simulator runtime's)"
    assert old in s
    s = s.replace(old, "// applehost: the program and its libSystem are Apple's macOS's own, served through system calls\nbool darling_apple_userland;\n\n" + old, 1)
    open(p, "w").write(s)

p = src + "/xnu_syscall/bsd/bsd_syscall_table.c"
s = open(p).read()
if "__darling_applehost_interface" not in s:
    s += """
#ifndef VARIANT_DYLD
// applehost (applehost.c) serves a program of Apple's macOS through these
#include <stdbool.h>
#include <darling/emulation/xnu_syscall/mach/mach_syscall_table.h>
#include <darling/emulation/xnu_syscall/bsd/impl/bsdthread/bsdthread_register.h>
extern void* (*__darling_signal_enter_hook)(int, void*, void*);
extern void (*__darling_signal_exit_hook)(void*);
extern void* (*__darling_app_handler_enter_hook)(void);
extern void (*__darling_app_handler_exit_hook)(void*);
extern bool darling_apple_userland;
extern void (*__darling_thread_adopt_hook)(void*, int);

struct darling_applehost_interface
{
	void** bsd_table;
	unsigned long bsd_count;
	void** mach_table;
	unsigned long mach_count;
	void** thread_entry;
	void** wqthread_entry;
	void* (**signal_enter)(int, void*, void*);
	void (**signal_exit)(void*);
	void* (**app_handler_enter)(void);
	void (**app_handler_exit)(void*);
	bool* apple_userland;
	void (**thread_adopt)(void*, int);
};

__attribute__((visibility("default")))
const struct darling_applehost_interface* __darling_applehost_interface(void)
{
	static const struct darling_applehost_interface interface = {
		__bsd_syscall_table, sizeof(__bsd_syscall_table) / sizeof(__bsd_syscall_table[0]),
		__mach_syscall_table, sizeof(__mach_syscall_table) / sizeof(__mach_syscall_table[0]),
		(void**) &pthread_entry_point, (void**) &wqueue_entry_point,
		&__darling_signal_enter_hook, &__darling_signal_exit_hook,
		&__darling_app_handler_enter_hook, &__darling_app_handler_exit_hook,
		&darling_apple_userland,
		&__darling_thread_adopt_hook,
	};
	return &interface;
}
#endif
"""
    open(p, "w").write(s)
print("kernel patches in place")

# An IPv4 address with neither a broadcast address nor a point-to-point peer (the loopback's): XNU names the address
# itself as its destination, and configd reads it without looking (a fault in its interface walk at start).
p = src + "/xnu_syscall/bsd/helper/network/ifinfo.c"
s = open(p).read()
old = """		out.ifam.ifam_addrs |= RTA_BRD;
		p += put_sockaddr(p, af, a.broadcast, 0);
	}
"""
if old in s and "the loopback's destination" not in s:
    s = s.replace(old, old[:-3] + """	} else if (af == AF_INET) {
		out.ifam.ifam_addrs |= RTA_BRD; // the loopback's destination: itself
		p += put_sockaddr(p, af, own, 0);
	}
""", 1)
    open(p, "w").write(s)

# getattrlist: the sizes of five volume attributes that are packed (extended mount flags, the file system type's
# name, its subtype, the owner, the space used) were missing from the count of the fixed part, so with any of them
# asked for the strings began inside it and later fields wrote over them: a volume's mount point, device and type
# name came back as garbage (Time Machine's look at "/" then threw in lsd, at every bundle registration).
p = src + "/../include/xnu_syscall/bsd/helper/xattr/getattrlist_generic.c"
s = open(p).read()
old = "			8, 32, 16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 40, 0 };"
if old in s:
    s = s.replace(old, "			8, 32, 16, 4, 8, 4, 4, 8, 0, 0, 0, 0, 8, 8, 40, 0 };", 1)
    open(p, "w").write(s)

# ... and two volume attributes were packed out of XNU's order (bsd/vfs/vfs_attrlist.c, getvolattrlist): the space
# used comes right after the space available, the extended mount flags after the UUID. With either asked for, what
# follows was read shifted (Time Machine's request has the space used: its device name came out empty).
s = open(p).read()
used = """	if (vol & ATTR_VOL_SPACEUSED) // x86Sim
		getattr_put_u64(&p, (uint64_t) (sfs.f_blocks - sfs.f_bfree) * sfs.f_bsize);
"""
ext = """	if (vol & ATTR_VOL_MOUNTEXTFLAGS) // x86Sim: packed as XNU does, right after the mount flags
		getattr_put_u32(&p, 0);
"""
avail = """	if (vol & ATTR_VOL_SPACEAVAIL)
		getattr_put_u64(&p, (uint64_t) sfs.f_bavail * sfs.f_bsize);
"""
if used in s and ext in s and avail in s:
    s = s.replace(used, "", 1).replace(ext, "", 1)
    s = s.replace(avail, avail + used.replace(" // x86Sim", ""), 1)
    s = s.replace("	if (vol & ATTR_VOL_QUOTA_SIZE)\n", ext.replace(" // x86Sim: packed as XNU does, right after the mount flags", "") + "	if (vol & ATTR_VOL_QUOTA_SIZE)\n", 1)
    open(p, "w").write(s)

# ... and of a file's extended common attributes (FSOPT_ATTR_CMN_EXTENDED) four were never returned: the path
# relative to the volume, the recursive generation count, the attribution tag and how many files share its content
# (APFS answers all of them: a path, 0, 0 and 1 for a file that is no clone), and the volume listed none of the
# extended ones as its own. CoreFoundation asks a file for its clone ID only when the volume lists it, and gives no
# NSURLFileContentIdentifierKey otherwise. The
# simulator's SpringBoard names a wallpaper snapshot's picture cache by that number: without it the cache was
# never rebuilt for a new snapshot, the snapshot was never shown, and the home screen kept the poster's live
# layers, whose floating layer adds to the background where its alpha is zero (the wallpaper's upper part came
# out twice as bright as a Mac's).
p = src + "/../include/xnu_syscall/bsd/helper/xattr/getattrlist_generic.c"
s = open(p).read()
if "a file that is no clone has one reference" not in s:
    old = """		| ATTR_CMNEXT_REALFSID | ATTR_CMNEXT_PRIVATESIZE | ATTR_CMNEXT_EXT_FLAGS | ATTR_CMNEXT_CLONEID;
	if (!fullpath[0])
		cmnext &= ~ATTR_CMNEXT_NOFIRMLINKPATH;
"""
    assert s.count(old) == 1
    s = s.replace(old, """		| ATTR_CMNEXT_REALFSID | ATTR_CMNEXT_PRIVATESIZE | ATTR_CMNEXT_EXT_FLAGS | ATTR_CMNEXT_CLONEID
		| ATTR_CMNEXT_RELPATH | ATTR_CMNEXT_RECURSIVE_GENCOUNT | ATTR_CMNEXT_ATTRIBUTION_TAG | ATTR_CMNEXT_CLONE_REFCNT;
	if (!fullpath[0])
		cmnext &= ~(ATTR_CMNEXT_NOFIRMLINKPATH | ATTR_CMNEXT_RELPATH);
""")
    old = """	if (cmnext & ATTR_CMNEXT_RELPATH)
		getattr_put_ref(&p, "");
"""
    assert s.count(old) == 1
    s = s.replace(old, """	if (cmnext & ATTR_CMNEXT_RELPATH)
		getattr_put_ref(&p, fullpath);
""")
    old = """	if (cmnext & ATTR_CMNEXT_CLONE_REFCNT)
		getattr_put_u32(&p, 0);
"""
    assert s.count(old) == 1
    s = s.replace(old, """	if (cmnext & ATTR_CMNEXT_CLONE_REFCNT)
		getattr_put_u32(&p, 1); // a file that is no clone has one reference
""")
    # ... and a volume said it has none of them (ATTR_VOL_ATTRIBUTES: the fork word of the valid and native sets,
    # 0x1ffc on APFS, was 0), which is where CoreFoundation looks before it asks a file for any
    old = "			ATTR_VOL_VALIDMASK, ATTR_DIR_VALIDMASK, ATTR_FILE_VALIDMASK & ~ATTR_FILE_DATAEXTENTS, 0,\n"
    assert s.count(old) == 1
    s = s.replace(old, "			ATTR_VOL_VALIDMASK, ATTR_DIR_VALIDMASK, ATTR_FILE_VALIDMASK & ~ATTR_FILE_DATAEXTENTS, ATTR_CMNEXT_VALIDMASK,\n")
    open(p, "w").write(s)

# A program started suspended (POSIX_SPAWN_START_SUSPENDED) is a stopped process on XNU, which SIGCONT sets going:
# LaunchServices starts every application that way and has launchservicesd send the SIGCONT once the application is
# on record. The emulation suspended the task instead, which only task_resume undoes, and the application never ran.
p = src + "/linux_premigration/signal/sigexc.c"
s = open(p).read()
if "started suspended: a stopped process" not in s:
    old = "		task_suspend(mach_task_self());\n"
    assert s.count(old) == 1
    s = s.replace(old, "		LINUX_SYSCALL(__NR_kill, LINUX_SYSCALL(__NR_getpid), 19 /* SIGSTOP */); // started suspended: a stopped process\n")
    open(p, "w").write(s)

# "/.resolve/<flags>/<path>" (macOS 26+) is <path> resolved under the rules the number names (no symlinks, no
# firmlinks and the like): what Setup Assistant's framework builds to look for /var/db/.AppleSetupDone, so that
# loginwindow took every boot for the first and started Setup Assistant. Taken literally the path is a tree that is
# not there. The prefix is dropped; of the rules, none is kept. (One for patches/darling-arm64 once iOS needs it.)
p = src + "/linux_premigration/vchroot_userspace.c"
s = open(p).read()
if '"/.resolve/"' not in s:
    old = """	if (*input_path == '\\0')
		return -LINUX_ENOENT;
"""
    assert s.count(old) == 1
    s = s.replace(old, """	if (strncmp(input_path, "/.resolve/", 10) == 0)
	{
		const char* rest = input_path + 10;
		while (*rest >= '0' && *rest <= '9')
			rest++;
		if (rest > input_path + 10 && *rest == '/')
			input_path = rest;
	}

""" + old)
    open(p, "w").write(s)
# "/.nofollow/<path>" (macOS 26+ too) is <path> with no symbolic link followed in any part of it. Foundation's file
# wrappers read a document package's files that way: Icon Composer's ictool, which actool runs for an app's .icon,
# said 'The "icon.json" entry must be a regular file' (the open had failed with ENOENT) and Visor's app did not
# build. The prefix is dropped here as well, and the rule with it: a link in the path is followed.
s = open(p).read()
if '"/.nofollow/"' not in s:
    old = """	if (*input_path == '\\0')
		return -LINUX_ENOENT;
"""
    assert s.count(old) == 1
    s = s.replace(old, """	if (strncmp(input_path, "/.nofollow/", 11) == 0)
		input_path += 10;

""" + old)
    open(p, "w").write(s)

# dup2() of a descriptor onto itself answers that descriptor. Linux on arm64 has only dup3, which refuses the pair
# (EINVAL); the emulation meant to catch that, but compared the negative result with the positive number, so the
# error came back. In a posix_spawn's file actions that pair has a meaning of its own: the child keeps the
# descriptor (its close-on-exec flag is cleared), which is how Xcode's actool hands its output to the asset agent
# it starts; the spawn failed with "Invalid argument". (One for patches/darling-arm64 too.)
p = src + "/xnu_syscall/bsd/impl/unistd/dup2.c"
s = open(p).read()
if "ret == -LINUX_EINVAL" not in s:
    old = "		if (ret == LINUX_EINVAL && fd_from == fd_to)\n"
    assert s.count(old) == 1
    s = s.replace(old, "		if (ret == -LINUX_EINVAL && fd_from == fd_to)\n")
    open(p, "w").write(s)
p = src + "/xnu_syscall/bsd/impl/process/posix_spawn.c"
s = open(p).read()
if "onto itself: the child keeps it" not in s:
    old = """						ret = sys_dup2(act->psfaa_filedes, act->psfaa_dup2args.psfad_newfiledes);
						if (ret < 0)
							goto fail;
"""
    assert s.count(old) == 1
    s = s.replace(old, old + """						if (act->psfaa_filedes == act->psfaa_dup2args.psfad_newfiledes)
						{
							// onto itself: the child keeps it
							ret = sys_fcntl_nocancel(act->psfaa_filedes, F_GETFD, 0);
							if (ret >= 0)
								sys_fcntl_nocancel(act->psfaa_filedes, F_SETFD, ret & ~FD_CLOEXEC);
						}
""")
    open(p, "w").write(s)

# A program that marks every descriptor close-on-exec before it starts another (sudo does, from 3 up, with
# fcntl(F_SETFD)) marked the emulation's own too: the socket to darlingserver and the pipe that says the process
# lives, which the next program inherits by number. That program then died at once ("Bad system call" under sudo).
# The emulation's descriptors keep their flags, as posix_spawn's close-on-exec default already leaves them.
p = src + "/xnu_syscall/bsd/impl/fcntl/fcntl.c"
s = open(p).read()
if "the emulation's own descriptors keep their flags" not in s:
    old = """		case F_SETFD:
			if (arg & ~FD_CLOEXEC)
				return -EINVAL;
"""
    assert s.count(old) == 1
    s = s.replace(old, old + """			if (guard_table_check(fd, guard_flag_prevent_close))
				return 0; // the emulation's own descriptors keep their flags
""")
    if "common/guarded/table.h" not in s:
        s = s.replace("#include <darling/emulation/common/simple.h>\n", "#include <darling/emulation/common/simple.h>\n#include <darling/emulation/common/guarded/table.h>\n", 1)
    open(p, "w").write(s)

# inotify_init() on arm64 (Linux has only inotify_init1 there) made the instance and returned nothing: its caller
# got whatever was in the register. libkqueue's file watches (EVFILT_VNODE) then asked for a watch on a descriptor
# that was no inotify instance (EINVAL: with install.sh's change of the x86-64 system call numbers there, the two
# reasons no file watch ever worked on arm64).
p = src + "/linux_premigration/ext/inotify_init.c"
s = open(p).read()
if "return inotify_init1(0);" not in s:
    old = "		inotify_init1(0);\n"
    assert s.count(old) == 1
    s = s.replace(old, "		return inotify_init1(0);\n")
    open(p, "w").write(s)

# kern.proc lists a process that has ended and is not yet waited for, as XNU does: the emulation left out every
# process the server no longer has a task for, and a zombie has none. Bazel's process-wrapper waits for a spawned
# command's process group by asking for the group's processes until only its leader, by then a zombie, is left;
# given no process at all it stopped with "Must have found the group leader at least" and no action ever ran.
p = src + "/xnu_syscall/bsd/helper/misc/sysctl_proc.c"
s = open(p).read()
if "proc_is_zombie" not in s:
    old = "static struct kinfo_proc_chain* load_proc(const char* name, int what, int flag)\n{\n"
    assert old in s
    s = s.replace(old, """static bool proc_is_zombie(const char* name)
{
	char path[56];
	char stat[1024];
	__simple_sprintf(path, "/proc/%s/stat", name);
	if (!read_string(path, stat, sizeof(stat)))
		return false;
	// (pid, the name in parentheses, which may hold parentheses and spaces of its own, then the state)
	const char* end = strrchr(stat, ')');
	return end != NULL && end[1] == ' ' && end[2] == 'Z';
}

""" + old, 1)
    old = """	if (dserver_rpc_task_is_64_bit(kinfo->kinfo.kp_proc.p_pid, &is_64_bit) < 0) {
		goto retnull;
	}
"""
    assert old in s
    s = s.replace(old, """	if (dserver_rpc_task_is_64_bit(kinfo->kinfo.kp_proc.p_pid, &is_64_bit) < 0) {
		if (!proc_is_zombie(name))
			goto retnull;
		is_64_bit = true;
	}
""", 1)
    old = """			if (dserver_rpc_task_is_64_bit(pid, &is_64_bit) < 0)
			{
				pos += dent->d_reclen;
				continue;
			}
"""
    assert old in s
    s = s.replace(old, """			if (dserver_rpc_task_is_64_bit(pid, &is_64_bit) < 0 && !proc_is_zombie(dent->d_name))
			{
				pos += dent->d_reclen;
				continue;
			}
""", 1)
    open(p, "w").write(s)
if "static bool proc_is_zombie(const char* name);" not in s:
    # (declared before the list is walked, where it is first used)
    old = "static bool kernel_proc_matches(int what, int flag)\n"
    assert old in s
    s = s.replace(old, "static bool proc_is_zombie(const char* name);\n" + old, 1)
    open(p, "w").write(s)

# kern.proc.pid.<pid> reads that one process. The emulation walked all of /proc for it and filled in every process
# there (two server calls, its stat and command line, and /proc/stat for the boot time, each) before dropping all but
# the one asked for: with 400 processes up, 12,000 Linux calls an answer. xcrun asks twice per run (60% of its 150 ms,
# and it stands in front of libtool, clang and the rest in a build). The boot time is read once per process, and the
# walk for the other kinds asks the server about each process once, not twice.
s = open(p).read()
if "one process, by its pid" not in s:
    old = """	if (kernel_proc_matches(what, flag))
	{
		// Avoid loading process info unless really needed
"""
    assert s.count(old) == 1
    s = s.replace(old, """	// (one process, by its pid: XNU answers with none, and no error, when there is no such process)
	if (what == KERN_PROC_PID && flag > 0)
	{
		char name[16];
		__simple_sprintf(name, "%d", flag);
		struct kinfo_proc_chain* one = load_proc(name, what, flag);
		unsigned long need = one ? sizeof(struct kinfo_proc) : 0;
		if (out == NULL || *buflen < need)
			ret = out ? -ENOMEM : 0;
		else if (one)
			memcpy(out, &one->kinfo, sizeof(struct kinfo_proc));
		*buflen = need;
		free_chain(one);
		return ret;
	}

""" + old, 1)
    old = """			if (dserver_rpc_task_is_64_bit(pid, &is_64_bit) < 0 && !proc_is_zombie(dent->d_name))
			{"""
    assert s.count(old) == 1
    s = s.replace(old, """			// (load_proc asks the same itself: here only when the processes are merely counted)
			if (what == KERN_PROC_ALL && *buflen == 0 && dserver_rpc_task_is_64_bit(pid, &is_64_bit) < 0 && !proc_is_zombie(dent->d_name))
			{""", 1)
    old = """	struct rdline_buffer rbuf;
	int statfd = sys_open_nocancel("/proc/stat", BSD_O_RDONLY, 0);

	if (statfd < 0)
		return false;
"""
    assert s.count(old) == 1
    s = s.replace(old, """	// (the boot time does not change: read once; two threads reading at once store the same value)
	static uint64_t boot_time;
	if (boot_time != 0)
	{
		long ticks = native_sysconf(_SC_CLK_TCK);
		*sec = boot_time + starttime / ticks;
		*usec = (starttime % ticks) * 1000000 / ticks;
		return true;
	}
	struct rdline_buffer rbuf;
	int statfd = sys_open_nocancel("/proc/stat", BSD_O_RDONLY, 0);

	if (statfd < 0)
		return false;
""", 1)
    old = """	long ticks_per_sec = native_sysconf(_SC_CLK_TCK);
	*sec = btime + starttime / ticks_per_sec;"""
    assert s.count(old) == 1
    s = s.replace(old, """	boot_time = btime;
	long ticks_per_sec = native_sysconf(_SC_CLK_TCK);
	*sec = btime + starttime / ticks_per_sec;""", 1)
    open(p, "w").write(s)

# lseek's SEEK_HOLE and SEEK_DATA are 3 and 4 on Darwin and 4 and 3 on Linux, and went to Linux as they came. Apple's
# cp looks for a file's data with them (copyfile, to keep holes): asked for the next data it was told where the next
# hole is, the end of the file, took the whole file for a hole and made a copy of the right length with nothing in
# it. rules_applecross stages LLVM with `cp -a`: clang++ "cannot execute binary file".
p = src + "/xnu_syscall/bsd/impl/unistd/lseek.c"
s = open(p).read()
if "Darwin's SEEK_HOLE" not in s:
    old = "	long long ret;\n\n#ifdef __NR__llseek\n"
    assert old in s
    s = s.replace(old, """	long long ret;

	// Darwin's SEEK_HOLE is 3 and its SEEK_DATA 4; Linux has them the other way round
	if (whence == 3)
		whence = 4;
	else if (whence == 4)
		whence = 3;

#ifdef __NR__llseek
""", 1)
    open(p, "w").write(s)

# What the emulation has to say (an fsctl it does not have, a proc_info flavor) goes to the program's standard error,
# not its standard output: `swift package dump-package` printed "fsctl: unsupported request ..." before its JSON,
# and rules_swift_package_manager could not read a package it had just fetched.
p = src + "/common/simple.c"
s = open(p).read()
old = "	LINUX_SYSCALL3(__NR_write, 1, buffer, __simple_strlen(buffer));\n}\n\n__attribute__ ((visibility (\"default\")))\nvoid __simple_kprintf("
if old in s:
    s = s.replace(old, old.replace("__NR_write, 1,", "__NR_write, 2,"), 1)
    open(p, "w").write(s)
else:
    assert "__NR_write, 2, buffer, __simple_strlen(buffer));\n}\n\n__attribute__ ((visibility (\"default\")))\nvoid __simple_kprintf(" in s, "simple.c: __simple_printf is not as expected"

# A real user ID beside the effective one. The emulation and its server keep one ID for a process, so getuid() and
# geteuid() always agreed. loginwindow becomes the user at login with the effective ID alone (a Mac's log: "After:
# uid=0, euid=501") and CoreFoundation, seeing the two differ, asks for that user's preferences agent by ID
# (xpc_connection_set_target_uid). With both 501 it asked its own launchd domain, which has none (launchd: "failed
# lookup: name = com.apple.cfprefsd.agent ... error = 151: A complete hack"), read no preference of the user's, and
# so never gave WindowServer the account's appearance: a Dark account logged in Light.
# The real ID is the process's own knowledge: fork() carries it, exec() does not, and other processes (proc_info,
# sysctl, audit tokens) still see one ID.
p = src + "/xnu_syscall/bsd/impl/unistd/getuid.c"
s = open(p).read()
if "real_uid_kept" not in s:
    old = "static int32_t stored_gid = -1;\n"
    assert old in s
    s = s.replace(old, old + """// the real user ID, while it is not the effective one (which is the one the server has)
static int real_uid_kept;
static int32_t real_uid;
""", 1)
    old = "long sys_getuid(void)\n{\n	int32_t uid;\n"
    assert old in s
    s = s.replace(old, """long __seteuid_keeping_real(int32_t euid) {
	int32_t now = -1;
	__getuidgid(&now, NULL);
	int32_t real = real_uid_kept ? real_uid : now;
	long ret = __setuidgid(euid, -1);
	if (ret == 0) {
		real_uid = real;
		real_uid_kept = real != euid;
	}
	return ret;
};

long __setuid_real_too(int32_t uid) {
	long ret = __setuidgid(uid, -1);
	if (ret == 0) {
		real_uid_kept = 0;
	}
	return ret;
};

""" + old + "	if (real_uid_kept)\n		return (uint32_t) real_uid;\n", 1)
    open(p, "w").write(s)
# (each of the other three files checked for its own part: once all four were skipped when getuid.c had its part, so
# a file put back by itself kept the old code)
p = src + "/../include/xnu_syscall/bsd/impl/unistd/getuid.h"
s = open(p).read()
if "__seteuid_keeping_real" not in s:
    old = "long __setuidgid(int32_t uid, int32_t gid);\n"
    assert old in s
    open(p, "w").write(s.replace(old, old + "long __seteuid_keeping_real(int32_t euid);\nlong __setuid_real_too(int32_t uid);\n", 1))
for name, call in (("seteuid", "__seteuid_keeping_real(euid)"), ("setuid", "__setuid_real_too(uid)")):
    p = src + "/xnu_syscall/bsd/impl/unistd/" + name + ".c"
    s = open(p).read()
    if call not in s:
        old = "	return __setuidgid(" + ("euid" if name == "seteuid" else "uid") + ", -1);\n"
        assert old in s
        open(p, "w").write(s.replace(old, "	return " + call + ";\n", 1))
# The real IDs kept while they differ from the effective ones are the server's now (install.sh, real_ids), so a fork
# and an exec keep them as on a Mac; above they were this process's memory, which an exec replaces. The functions keep
# their names (seteuid.c and setuid.c call them); getgid, setgid and setegid keep a real group ID the same way. Each
# file is edited where its part is missing.
p = src + "/xnu_syscall/bsd/impl/unistd/getuid.c"
s = open(p).read()
if "__getrealids" not in s:
    old = "// the real user ID, while it is not the effective one (which is the one the server has)\nstatic int real_uid_kept;\nstatic int32_t real_uid;\n"
    assert old in s
    s = s.replace(old, """// the real user and group IDs while they differ from the effective ones, as the server keeps them (it did keep them
// here, real_uid_kept, until an exec had to keep them too): -1 none kept, -2 not fetched yet
static int32_t kept_uid = -2;
static int32_t kept_gid = -2;
""", 1)
    a = s.index("long __seteuid_keeping_real(int32_t euid) {")
    b = s.index("long sys_getuid(void)")
    s = s[:a] + """void __getrealids(int32_t* uid, int32_t* gid) {
	libsimple_rwlock_lock_write(&uidgid_rwlock);
	if (kept_uid == -2) {
		if (dserver_rpc_real_ids(0, -1, -1, &kept_uid, &kept_gid) < 0) {
			kept_uid = kept_gid = -1;
		}
	}
	if (uid) {
		*uid = kept_uid;
	}
	if (gid) {
		*gid = kept_gid;
	}
	libsimple_rwlock_unlock_write(&uidgid_rwlock);
};

long __setrealids(int32_t uid, int32_t gid) {
	int32_t old_uid, old_gid;
	libsimple_rwlock_lock_write(&uidgid_rwlock);
	int ret = dserver_rpc_real_ids(1, uid, gid, &old_uid, &old_gid);
	if (ret == 0) {
		kept_uid = uid;
		kept_gid = gid;
	}
	libsimple_rwlock_unlock_write(&uidgid_rwlock);
	return ret < 0 ? errno_linux_to_bsd(ret) : 0;
};

long __seteuid_keeping_real(int32_t euid) {
	int32_t now = -1, real_kept = -1, gid_kept = -1;
	__getuidgid(&now, NULL);
	__getrealids(&real_kept, &gid_kept);
	int32_t real = real_kept != -1 ? real_kept : now;
	long ret = __setuidgid(euid, -1);
	if (ret == 0) {
		__setrealids(real != euid ? real : -1, gid_kept);
	}
	return ret;
};

long __setuid_real_too(int32_t uid) {
	long ret = __setuidgid(uid, -1);
	if (ret == 0) {
		int32_t gid_kept = -1;
		__getrealids(NULL, &gid_kept);
		__setrealids(-1, gid_kept);
	}
	return ret;
};

""" + s[b:]
    old = "long sys_getuid(void)\n{\n	int32_t uid;\n	if (real_uid_kept)\n		return (uint32_t) real_uid;\n"
    assert old in s, "getuid.c: sys_getuid is not as expected"
    s = s.replace(old, "long sys_getuid(void)\n{\n	int32_t uid, real_kept = -1;\n	__getrealids(&real_kept, NULL);\n	if (real_kept != -1)\n		return (uint32_t) real_kept;\n", 1)
    open(p, "w").write(s)
p = src + "/../include/xnu_syscall/bsd/impl/unistd/getuid.h"
s = open(p).read()
if "__getrealids" not in s:
    old = "long __setuid_real_too(int32_t uid);\n"
    assert old in s
    open(p, "w").write(s.replace(old, old + "void __getrealids(int32_t* uid, int32_t* gid);\nlong __setrealids(int32_t uid, int32_t gid);\n", 1))
p = src + "/xnu_syscall/bsd/impl/unistd/getgid.c"
s = open(p).read()
if "__getrealids" not in s:
    old = "	int32_t gid;\n	__getuidgid(NULL, &gid);\n"
    assert old in s
    open(p, "w").write(s.replace(old, "	int32_t gid, real_kept = -1;\n	__getrealids(NULL, &real_kept);\n	if (real_kept != -1)\n		return (uint32_t) real_kept;\n	__getuidgid(NULL, &gid);\n", 1))
p = src + "/xnu_syscall/bsd/impl/unistd/setgid.c"
s = open(p).read()
if "__getrealids" not in s:
    old = "	return __setuidgid(-1, gid);\n"
    assert old in s
    open(p, "w").write(s.replace(old, "	long ret = __setuidgid(-1, gid);\n	if (ret == 0) {\n		int32_t uid_kept = -1;\n		__getrealids(&uid_kept, NULL);\n		__setrealids(uid_kept, -1);\n	}\n	return ret;\n", 1))
p = src + "/xnu_syscall/bsd/impl/unistd/setegid.c"
s = open(p).read()
if "__getrealids" not in s:
    old = "	return __setuidgid(-1, egid);\n"
    assert old in s
    open(p, "w").write(s.replace(old, """	int32_t now = -1, uid_kept = -1, real_kept = -1;
	__getuidgid(NULL, &now);
	__getrealids(&uid_kept, &real_kept);
	int32_t real = real_kept != -1 ? real_kept : now;
	long ret = __setuidgid(-1, egid);
	if (ret == 0) {
		__setrealids(uid_kept, real != egid ? real : -1);
	}
	return ret;
""", 1))
# "In the container, everything is owned by us": a file's owner (stat), clonefile's check, and the IDs proc_info and
# sysctl report are the calling process's IDs. They were getuid()'s, which was always the effective ID; now that the
# real one can differ (a set-user-ID program, seteuid()), they are the effective ones, as a Mac's file ownership and
# permission checks are: sudo, root by its effective ID, finds its own files root's ("/var/db/sudo/ts is owned by uid
# 501, should be 0" otherwise). Each file is edited where its part is missing.
for name, gids in (("conversion/stat/common.c", True), ("xnu_syscall/bsd/impl/misc/proc_info.c", True),
                   ("xnu_syscall/bsd/helper/misc/sysctl_proc.c", True), ("xnu_syscall/bsd/impl/misc/clonefile.c", False)):
    p = src + "/" + name
    s = open(p).read()
    if "unistd/geteuid.h" not in s:
        assert "sys_getuid()" in s, name
        s = s.replace("sys_getuid()", "sys_geteuid()")
        incl = "#include <darling/emulation/xnu_syscall/bsd/impl/unistd/geteuid.h>\n"
        if gids:
            s = s.replace("sys_getgid()", "sys_getegid()")
            incl += "#include <darling/emulation/xnu_syscall/bsd/impl/unistd/getegid.h>\n"
        old = "#include <darling/emulation/xnu_syscall/bsd/impl/unistd/getuid.h>\n"
        assert s.count(old) == 1, name
        s = s.replace(old, old + incl, 1)
        open(p, "w").write(s)
# fcntl(F_SETNOSIGPIPE) and F_GETNOSIGPIPE: XNU's per-descriptor form of SO_NOSIGPIPE. The emulation had the socket
# option only and answered EINVAL here. Xcode's test harness sets it on each socket it talks to the test daemon
# through ("Unable to disable SIGPIPE for FD 68: 22", from xcodebuild and from testmanagerd; a Mac logs neither).
# A descriptor that is not a socket (a pipe) is answered 0 and left as it is.
p = src + "/xnu_syscall/bsd/impl/fcntl/fcntl.c"
s = open(p).read()
if "F_SETNOSIGPIPE" not in s:
    old = "		case F_GETPROTECTIONCLASS:\n		case F_SETPROTECTIONCLASS:\n"
    assert old in s
    s = s.replace(old, """		case 73: // F_SETNOSIGPIPE
		{
			long set = socket_nosigpipe_set(fd, arg != 0);
			return set == -ENOTSOCK ? 0 : set;
		}
		case 74: // F_GETNOSIGPIPE
		{
			int on = 0;
			return socket_nosigpipe_get(fd, &on) == 0 && on ? 1 : 0;
		}
""" + old, 1)
    open(p, "w").write(s)

# proc_info's signal and terminate calls that name a process by its audit token, and the "delegate" ones made for
# another process (libproc: proc_signal_with_audittoken, proc_terminate_with_audittoken, proc_signal_delegate,
# proc_terminate_delegate). launchd ends a job that another process asked it to boot out with the last of them, and
# CoreSimulator shuts a simulator down by having launchd boot out the job that is the simulator's launchd_sim: the
# emulation said ENOTSUP ("could not terminate service: 45: Operation not supported", then "Service did not exit 9
# seconds after SIGKILL"), `simctl shutdown` never returned, and an xcodebuild that had booted the simulator itself
# never ended. They do what proc_terminate (7) and kill do, for the process the token names; who asked is not kept.
p = src + "/xnu_syscall/bsd/impl/misc/proc_info.c"
s = open(p).read()
if "PROC_INFO_CALL_DELEGATE_TERMINATE" not in s:
    old = "		case 9: // PROC_INFO_CALL_PIDRUSAGE: proc_pid_rusage (x86Sim Align 1)\n"
    assert s.count(old) == 1
    s = s.replace(old, """		case 0x11: // PROC_INFO_CALL_SIGNAL_AUDITTOKEN (the signal is `flavor`; the buffer is the token)
		case 0x12: // PROC_INFO_CALL_TERMINATE_AUDITTOKEN
		case 0x13: // PROC_INFO_CALL_DELEGATE_SIGNAL (the buffer is two tokens: who asked, then the process)
		case 0x14: // PROC_INFO_CALL_DELEGATE_TERMINATE
		{
			bool delegate = callnum >= 0x13;
			if (buffer == NULL || bufsize < (delegate ? 64 : 32))
				return -EINVAL;
			int target = (int) ((const uint32_t*) buffer)[(delegate ? 8 : 0) + 5]; // (a token's sixth word is the pid)
			if (target <= 0 || target == (int) sys_getpid())
				return -EPERM;
			if (callnum == 0x11 || callnum == 0x13)
				return sys_kill(target, (int) flavor, 1);
			return sys_proc_info(7 /* PROC_INFO_CALL_TERMINATE */, target, 0, 0, NULL, 0);
		}
""" + old, 1)
    open(p, "w").write(s)

# A workloop's servicer thread hands back changes when it parks; their errors were queued as events and a new
# servicer started for them (XNU gives them to the thread that is returning, which still holds the workloop). The
# usual one is ENOENT for an EV_DELETE: libdispatch deletes a source's knote in a deferred change and has closed the
# descriptor by then, which removed the knote already. libdispatch only logs that one, and may have destroyed the
# workloop once its last source was gone: the new servicer then ran on a freed workloop. xcodebuild ended that way,
# "Segmentation fault: 11" in _dispatch_workloop_worker_thread just after "All tests passed", one run in ten.
# Such an error is dropped here; other errors still go to a new servicer.
p = src + "/xnu_syscall/bsd/impl/kqueue/kevent_qos.c"
s = open(p).read()
if "a knote that is gone already was to be deleted" not in s:
    old = "	if (nerr < 0)\n		nerr = 0;\n\n	libsimple_lock_lock(&wl_lock);\n	// the servicer is never the owner (XNU kqueue_threadreq_bind)\n"
    assert s.count(old) == 1
    s = s.replace(old, """	if (nerr < 0)
		nerr = 0;
	{
		// (a knote that is gone already was to be deleted: nothing to say)
		int kept = 0;
		for (int i = 0; i < nerr; i++)
			if (!((errors[i].flags & EV_DELETE) && (errors[i].flags & EV_ERROR) && errors[i].data == ENOENT))
				errors[kept++] = errors[i];
		nerr = kept;
	}

	libsimple_lock_lock(&wl_lock);
	// the servicer is never the owner (XNU kqueue_threadreq_bind)
""", 1)
    open(p, "w").write(s)

# The path walk asks about a whole path at once. Every path a program gives (open, stat, access and the rest) is
# turned into Linux's by a walk that lstat()s it a component at a time, each one a walk of Linux's own from the
# root down again, so a path twenty directories deep (any file in Bazel's sandbox) cost twenty calls and two hundred
# directory looks. A compiler does little else than look for files: with Visor's C++ compiling in Bazel's sandbox,
# a third of each clang's time was in those lstat()s, more than in its own code, and the compiles ran at 50 to 70%
# system time. The walk looks for two things on the way, a symbolic link (an absolute one is resolved inside the
# prefix, not from Linux's root) and a name that differs in case; Linux's openat2 with RESOLVE_NO_SYMLINKS answers
# both in one call: it opens the path only if every part of it is there as written and none is a link, and then the
# path is the plain concatenation.
# - walk_whole: the whole path, or what a link says, or what is left after a link. One call when it is all there.
# - walk_ahead, when it is not (a missing file, a link on the way: the sandbox is made of links): the longest start
#   of the path that is, found by halving, its directory first. The walk goes on from there as it always did.
# Parts the walk gives a meaning of its own (".", "..", an empty one, /Volumes/SystemRoot alone) are left to it.
p = src + "/linux_premigration/vchroot_userspace.c"
s = open(p).read()
if "walk_whole" not in s:
    old = "static int vchroot_run(const char* path, struct context* ctxt);\n"
    assert s.count(old) == 1
    s = s.replace(old, old + """#ifdef __aarch64__
static bool walk_whole(const char* input, struct context* ctxt);
static const char* walk_ahead(const char* input, struct context* ctxt);
#endif
""", 1)
    old = "static int vchroot_run(const char* input_path, struct context* ctxt)\n{\n"
    assert s.count(old) == 1
    s = s.replace(old, """#ifdef __aarch64__
static bool walk_whole(const char* input, struct context* ctxt)
{
	char whole[4096];
	const bool absolute = *input == '/';
	const char* from = absolute ? ctxt->current_root : ctxt->current_path;
	int base = absolute ? ctxt->current_root_len : ctxt->current_path_len;
	while (*input == '/')
		input++;
	int length = 0;
	for (const char* part = input; *part; )
	{
		const char* end = part;
		while (*end && *end != '/')
			end++;
		const int n = end - part;
		if (n == 0 || (n == 1 && part[0] == '.') || (n == 2 && part[0] == '.' && part[1] == '.'))
			return false;
		length = end - input;
		if (!*end)
			break;
		part = end + 1;
		if (!*part)
			return false; // (a slash at the end)
	}
	if (length == 0 || base + length + 2 > (int) sizeof(whole))
		return false;
	memcpy(whole, from, base);
	whole[base] = '/';
	memcpy(whole + base + 1, input, length + 1);
	// (the way out, <prefix>/Volumes/SystemRoot/<path>, is Linux's own <path>, as the walk has it: by its name alone.
	// Where every process's own libraries are, .../usr/local/libexec/darling/usr/lib/system: ten looks a library.)
	const char* new_root = ctxt->current_root;
	if (ctxt->current_root_len > 0 && strncasecmp_l(whole + ctxt->current_root_len, EXIT_PATH, sizeof(EXIT_PATH) - 1, LC_C_LOCALE) == 0)
	{
		const char* next = whole + ctxt->current_root_len + sizeof(EXIT_PATH) - 1;
		if (*next == 0)
			return false;
		if (*next == '/')
		{
			length = strlen(next + 1);
			if (length == 0)
				return false;
			memmove(whole + 1, next + 1, length + 1);
			whole[0] = '/';
			base = 0;
			new_root = "";
		}
	}
	// (O_PATH: nothing is opened for reading, no device or FIFO is touched; with O_NOFOLLOW a link as the last part
	// is itself the answer, which is what a walk that does not follow gives)
	struct { unsigned long long flags, mode, resolve; } how = { 010000000 /* O_PATH */ | 02000000 /* O_CLOEXEC */
		| (ctxt->follow ? 0 : 0100000 /* O_NOFOLLOW, arm64's */), 0, 0x04 /* RESOLVE_NO_SYMLINKS */ };
	int fd = LINUX_SYSCALL(437 /* openat2 */, LINUX_AT_FDCWD, whole, &how, sizeof(how));
	if (fd < 0)
		return false;
	LINUX_SYSCALL(__NR_close, fd);
	memcpy(ctxt->current_path, whole, base + length + 2);
	ctxt->current_path_len = base + 1 + length;
	if (new_root != ctxt->current_root)
	{
		ctxt->current_root = new_root;
		ctxt->current_root_len = 0;
	}
	return true;
}

// For a path that is not all there as written: the longest start of it that is becomes the walk's place, and what
// is left of the path is the answer (the path itself when no start of it is).
static const char* walk_ahead(const char* input, struct context* ctxt)
{
	char part[4096];
	int ends[64], count = 0;
	const char* at = input;
	while (*at == '/')
		at++;
	while (*at)
	{
		while (*at && *at != '/')
			at++;
		if (count == 64 || at - input >= (int) sizeof(part))
			return input;
		ends[count++] = at - input;
		while (*at == '/')
			at++;
	}
	if (count < 2 || (input[0] == '.' && (input[1] == '/' || (input[1] == '.' && input[2] == '/'))))
		return input; // (nothing to halve, or a start that is the walk's own)
	const char* const root = ctxt->current_root;
	// (what the walk has so far is only there for a path that goes on from it)
	const bool relative = *input != '/';
	const int root_len = ctxt->current_root_len, path_len = relative ? ctxt->current_path_len : 0;
	const bool follow = ctxt->follow;
	ctxt->follow = true; // (a link as a directory on the way is the walk's to resolve)
	// (the starts that end at ends[low] and before are there, those from ends[high] on are not; the whole path, which
	// has been asked about, is not. The directory of the last part first: a file that is missing, or is a link.)
	int low = -1, high = count - 1, taken = -1;
	for (int middle = high - 1; low < high - 1; middle = (low + high + 1) / 2)
	{
		ctxt->current_root = root;
		ctxt->current_root_len = root_len;
		if (relative)
		{
			ctxt->current_path_len = path_len;
			ctxt->current_path[path_len] = 0;
		}
		memcpy(part, input, ends[middle]);
		part[ends[middle]] = 0;
		if (walk_whole(part, ctxt))
			low = taken = middle;
		else
		{
			high = middle;
			taken = -1;
		}
	}
	if (low >= 0 && taken != low)
	{
		ctxt->current_root = root;
		ctxt->current_root_len = root_len;
		if (relative)
		{
			ctxt->current_path_len = path_len;
			ctxt->current_path[path_len] = 0;
		}
		memcpy(part, input, ends[low]);
		part[ends[low]] = 0;
		if (!walk_whole(part, ctxt))
			low = -1; // (gone in between)
	}
	ctxt->follow = follow;
	if (low < 0)
	{
		ctxt->current_root = root;
		ctxt->current_root_len = root_len;
		if (relative)
		{
			ctxt->current_path_len = path_len;
			ctxt->current_path[path_len] = 0;
		}
		return input;
	}
	at = input + ends[low];
	while (*at == '/')
		at++;
	return at;
}
#endif

""" + old, 1)
    old = "	if (ctxt->symlink_depth > MAX_SYMLINK_DEPTH)\n		return -LINUX_ELOOP;\n"
    assert s.count(old) == 1
    s = s.replace(old, old + """
#ifdef __aarch64__
	bool walk_again = false;
	if (!ctxt->unknown_component)
	{
		if (walk_whole(input_path, ctxt))
			return 0;
		input_path = walk_ahead(input_path, ctxt);
	}
#endif
""", 1)
    import re
    # (after "." and "..", which the walk takes by the name alone, what is left of the path the same way: a compiler
    # asks for "./absl/base/config.h" and "a/b/../c.h" all day)
    m = re.findall(r"\n(\t+)// nothing to do\n", s)
    assert len(m) == 1
    s = s.replace("\n" + m[0] + "// nothing to do\n", "\n" + m[0] + "// nothing to do\n#ifdef __aarch64__\n" + m[0] + "walk_again = len == 1;\n#endif\n", 1)
    m = re.findall(r"\n(\t+)if \(len == 2 && input_path\[0\] == '\.' && input_path\[1\] == '\.'\) // \.\.\n\1\{\n", s)
    assert len(m) == 1
    old = "\n" + m[0] + "if (len == 2 && input_path[0] == '.' && input_path[1] == '.') // ..\n" + m[0] + "{\n"
    s = s.replace(old, old + "#ifdef __aarch64__\n" + m[0] + "\twalk_again = true;\n#endif\n", 1)
    # (after a link has been resolved, too)
    m = re.findall(r"\n(\t+)rv = vchroot_run\(link, ctxt\);\n", s)
    assert len(m) == 1
    s = s.replace("\n" + m[0] + "rv = vchroot_run(link, ctxt);\n", "\n" + m[0] + "rv = vchroot_run(link, ctxt);\n#ifdef __aarch64__\n" + m[0] + "walk_again = true;\n#endif\n", 1)
    old = "		input_path = end;\n		while (*input_path == '/')\n			input_path++;\n"
    assert s.count(old) == 1
    s = s.replace(old, old + """#ifdef __aarch64__
		if (walk_again && *input_path && !ctxt->unknown_component)
		{
			walk_again = false;
			if (walk_whole(input_path, ctxt))
				return 0;
			input_path = walk_ahead(input_path, ctxt);
		}
#endif
""", 1)
    open(p, "w").write(s)

# A name that is not there is not looked for twice. For a missing name the walk lists the whole directory, since the
# name may be there in another case (APFS does not tell cases apart, Linux's file systems do): an open, a getdents
# for every hundred names and a close, for every header a compiler does not find in an include directory and every
# library dyld does not find beside the others. A stat of a missing file took 4 us where a Mac takes 0.3, and Swift's
# compiler spent a ninth of an optimized compile in getdents. The first such listing of a directory now keeps a hash
# of every name in it (folded as the comparison folds: ASCII case), with the directory's identity and change time;
# while those still hold, a name whose hash is not among them is not there, for one stat of the directory. Kept per
# process, for 24 directories of up to 1024 names; not for a directory changed within the last second (a change in
# the same tick of the clock would not show), nor under /proc, /sys and /dev, whose times say nothing.
p = src + "/linux_premigration/vchroot_userspace.c"
s = open(p).read()
if "names_find" not in s:
    old = "static int vchroot_run(const char* input_path, struct context* ctxt)\n{\n"
    assert s.count(old) == 1
    s = s.replace(old, """#ifdef __aarch64__
struct names_dir
{
	unsigned long long dev, ino, mtime, mtime_nsec; // (ino 0: nothing kept)
	unsigned int count;
	unsigned int hashes[1024];
};
static struct names_dir names_dirs[24];
static int names_lock, names_next;

static unsigned int names_hash(const char* name, bool* ascii)
{
	unsigned int hash = 2166136261u;
	for (const unsigned char* at = (const unsigned char*) name; *at; at++)
	{
		unsigned char c = *at;
		if (c >= 0x80)
			*ascii = false;
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
		hash = (hash ^ c) * 16777619u;
	}
	return hash;
}

// The name a directory has for `name` (the same to a file system that does not tell cases apart), into `stored`:
// 1 found, 0 not there, -1 not answered here (the caller lists the directory itself, as it always did).
static int names_find(const char* dir, const char* name, char* stored, int stored_size)
{
	bool ascii = true;
	const unsigned int wanted = names_hash(name, &ascii);
	if (!ascii)
		return -1;
	const char* inside = (prefix_path_len > 0 && strncmp(dir, prefix_path, prefix_path_len) == 0) ? dir + prefix_path_len : dir;
	if (strncmp(inside, "/proc", 5) == 0 || strncmp(inside, "/sys", 4) == 0 || strncmp(inside, "/dev", 4) == 0)
		return -1;
	stat_t st;
	if (LINUX_SYSCALL(__NR_newfstatat, LINUX_AT_FDCWD, dir, &st, 0) != 0 || st.st_ino == 0)
		return -1;
	if (__atomic_exchange_n(&names_lock, 1, __ATOMIC_ACQUIRE))
		return -1; // (another thread is at it)
	for (int i = 0; i < 24; i++)
	{
		struct names_dir* d = &names_dirs[i];
		if (d->ino != st.st_ino || d->dev != st.st_dev || d->mtime != st.st_mtime || d->mtime_nsec != st.st_mtime_nsec)
			continue;
		int answer = 0;
		for (unsigned int j = 0; j < d->count; j++)
			if (d->hashes[j] == wanted)
			{
				answer = -1; // (a name like it is there: which one, the listing says)
				break;
			}
		__atomic_store_n(&names_lock, 0, __ATOMIC_RELEASE);
		return answer;
	}
	struct { long tv_sec, tv_nsec; } now = { 0, 0 };
	LINUX_SYSCALL(113 /* clock_gettime */, 0 /* CLOCK_REALTIME */, &now);
	bool keep = (unsigned long long) now.tv_sec > st.st_mtime + 1;
	int fd = LINUX_SYSCALL(__NR_openat, LINUX_AT_FDCWD, dir, LINUX_O_RDONLY | 02000000 /* O_CLOEXEC */);
	if (fd < 0)
	{
		__atomic_store_n(&names_lock, 0, __ATOMIC_RELEASE);
		return -1;
	}
	struct names_dir* d = &names_dirs[names_next];
	names_next = (names_next + 1) % 24;
	d->ino = 0;
	d->count = 0;
	int found = 0;
	char entries[8192];
	long length;
	while ((length = LINUX_SYSCALL(__NR_getdents64, fd, entries, sizeof(entries))) > 0)
		for (long at = 0; at < length; )
		{
			struct linux_dirent64* entry = (struct linux_dirent64*) &entries[at];
			bool plain = true;
			const unsigned int hash = names_hash(entry->d_name, &plain);
			// (a name with other than ASCII in it can be the same as an ASCII one, the Kelvin sign as K: such a
			// directory is listed every time)
			if (!plain || d->count == 1024)
				keep = false;
			else
				d->hashes[d->count++] = hash;
			if (!found && (!plain || hash == wanted) && darling_names_equivalent(entry->d_name, name))
			{
				if ((int) strlen(entry->d_name) < stored_size)
				{
					strcpy(stored, entry->d_name);
					found = 1;
				}
				else
					found = -2;
			}
			at += entry->d_reclen;
		}
	LINUX_SYSCALL(__NR_close, fd);
	if (keep && length == 0)
	{
		d->dev = st.st_dev;
		d->mtime = st.st_mtime;
		d->mtime_nsec = st.st_mtime_nsec;
		d->ino = st.st_ino;
	}
	__atomic_store_n(&names_lock, 0, __ATOMIC_RELEASE);
	return found == -2 ? 0 : found;
}
#endif

""" + old, 1)
    import re
    m = re.findall(r"\n(\t+)ctxt->current_path\[prevlen-1\] = '\\0';\n", s)
    assert len(m) == 1, m
    t = m[0]
    line = "\n" + t + "ctxt->current_path[prevlen-1] = '\\0';\n"
    s = s.replace(line, line + """#ifdef __aarch64__
""" + t + """char names_stored[256];
""" + t + """int names_found = names_find((prevlen > 1) ? ctxt->current_path : "/", ctxt->current_path + prevlen, names_stored, sizeof(names_stored));
""" + t + """if (names_found >= 0)
""" + t + """{
""" + t + """	const int stored_len = names_found ? strlen(names_stored) : 0;
""" + t + """	ctxt->current_path[prevlen-1] = '/';
""" + t + """	if (names_found && prevlen + stored_len + 2 <= sizeof(ctxt->current_path))
""" + t + """	{
""" + t + """		strcpy(ctxt->current_path + prevlen, names_stored);
""" + t + """		ctxt->current_path_len = prevlen + stored_len;
""" + t + """	}
""" + t + """	else
""" + t + """		ctxt->unknown_component = true;
""" + t + """	goto names_done;
""" + t + """}
#endif
""", 1)
    m = re.findall(r"\n(\t+)LINUX_SYSCALL\(__NR_close, dfd\);\n", s)
    assert len(m) == 1, m
    line = "\n" + m[0] + "LINUX_SYSCALL(__NR_close, dfd);\n"
    s = s.replace(line, line + "#ifdef __aarch64__\nnames_done: ;\n#endif\n", 1)
    open(p, "w").write(s)

# A thread's alternate signal stack is given back when the thread ends. sigexc_thread_setup maps one for every
# thread (56 KB, a guard page in it: two mappings) and sigexc_thread_exit, which unmaps it, was "not called at the
# moment": with applehost's own block for each thread, three mappings a thread stayed behind, and a process was
# ended by Linux's limit of 65,530 mappings at some 22,000 to 26,000 threads of its life (tools/threads/churn.c:
# abort, or libpthread's own trap, with nothing said). applehost calls it as the thread's last act before
# bsdthread_terminate, through the interface.
p = src + "/xnu_syscall/bsd/bsd_syscall_table.c"
s = open(p).read()
if "thread_exit" not in s and "__darling_applehost_interface" in s:
    old = "	void (**thread_adopt)(void*, int);\n};"
    assert s.count(old) == 1
    s = s.replace(old, "	void (**thread_adopt)(void*, int);\n	void (*thread_exit)(void);\n};", 1)
    old = "		&__darling_thread_adopt_hook,\n	};"
    assert s.count(old) == 1
    s = s.replace(old, "		&__darling_thread_adopt_hook,\n		&sigexc_thread_exit,\n	};", 1)
    old = "extern void (*__darling_thread_adopt_hook)(void*, int);\n"
    assert old in s
    s = s.replace(old, old + "extern void sigexc_thread_exit(void);\n", 1)
    open(p, "w").write(s)

# Where a process's dyld keeps its list of images, told to the server. Darling's dyld told it of its own list; the
# server's task_info(TASK_DYLD_INFO) waits until it has been told. Apple's dyld tells the kernel of its list
# (proc_info, PROC_INFO_CALL_SET_DYLD_IMAGES), which is the one a program of Apple's means when it asks: applehost
# passes that on, through the interface. (With applehost as one image no dyld of Darling's runs: nothing told the
# server, and the first task_info(TASK_DYLD_INFO) of a process never came back. Xcode's ibtoold asks it of itself.)
p = src + "/xnu_syscall/bsd/bsd_syscall_table.c"
s = open(p).read()
if "set_dyld_info" not in s and "__darling_applehost_interface" in s:
    old = "	void (*thread_exit)(void);\n};"
    assert s.count(old) == 1
    s = s.replace(old, "	void (*thread_exit)(void);\n	int (*set_dyld_info)(unsigned long long, unsigned long long);\n};", 1)
    old = "		&sigexc_thread_exit,\n	};"
    assert s.count(old) == 1
    s = s.replace(old, "		&sigexc_thread_exit,\n		&dserver_rpc_set_dyld_info,\n	};", 1)
    old = "extern void sigexc_thread_exit(void);\n"
    assert old in s
    s = s.replace(old, old + "extern int dserver_rpc_set_dyld_info(unsigned long long, unsigned long long);\n", 1)
    open(p, "w").write(s)

# Two things Darling's dyld asks the server as a process starts, and nothing else does (sigexc_setup, under
# VARIANT_DYLD): whether the process was to start suspended (posix_spawn's POSIX_SPAWN_START_SUSPENDED: it then stops
# itself until whoever spawned it lets it go), and whether it is traced already (it then raises SIGTRAP). applehost
# as one image asks them itself, through the interface.
s = open(p).read()
if "started_suspended" not in s and "__darling_applehost_interface" in s:
    old = "	int (*set_dyld_info)(unsigned long long, unsigned long long);\n};"
    assert s.count(old) == 1
    s = s.replace(old, "	int (*set_dyld_info)(unsigned long long, unsigned long long);\n	int (*started_suspended)(_Bool*);\n	int (*get_tracer)(int*);\n};", 1)
    old = "		&dserver_rpc_set_dyld_info,\n	};"
    assert s.count(old) == 1
    s = s.replace(old, "		&dserver_rpc_set_dyld_info,\n		&dserver_rpc_started_suspended,\n		&dserver_rpc_get_tracer,\n	};", 1)
    old = "extern int dserver_rpc_set_dyld_info(unsigned long long, unsigned long long);\n"
    assert old in s
    s = s.replace(old, old + "extern int dserver_rpc_started_suspended(_Bool*);\nextern int dserver_rpc_get_tracer(int*);\n", 1)
    open(p, "w").write(s)

# Two things the kernel side's own libraries ask Linux at every turn, answered without a call (arm64).
# - The CPU number. Darling's malloc and libdispatch ask for it on their hot paths (_os_cpu_number, an inline that
#   calls getcpu): 217 calls while a process's libraries start. Linux keeps it in the thread's rseq area, which glibc
#   registers for every thread at a fixed distance from the thread pointer; mldr says the distance in the commpage
#   (install.sh), and getcpu reads the number there. (On x86 the same inline reads RDTSCP.)
# - The clock. The kernel side's mach_absolute_time was a clock_gettime call (the emulation has no vDSO): 189 calls
#   in the same stretch. Where the commpage says Apple's code may read the counter itself (install.sh, "user
#   timebase"), the kernel side does the same sum the other way: counter plus offset is Apple's ticks, and a tick is
#   125/3 ns of Linux's CLOCK_MONOTONIC.
p = src + "/common/base.c"
s = open(p).read()
if "rseq" not in s:
    old = "	return linux_syscall(a1, a2, a3, a4, a5, a6, nr);\n}"
    assert s.count(old) == 1
    s = s.replace(old, """#if defined(__aarch64__)
	// getcpu from the thread's rseq area (mldr: its distance from the thread pointer, and a mark, in the commpage)
	if (nr == __NR_getcpu && a1 && *(const unsigned long*) 0xFFFFFCFE8ul == 0x7273657120757063ul)
	{
		unsigned long tp;
		__asm__ volatile("mrs %0, tpidr_el0" : "=r"(tp));
		const int cpu = *(const int*) (tp + *(const long*) 0xFFFFFCFE0ul + 4); // struct rseq: cpu_id
		if (cpu >= 0)
		{
			*(unsigned int*) a1 = (unsigned int) cpu;
			if (a2)
				*(unsigned int*) a2 = 0;
			return 0;
		}
	}
#endif
	return linux_syscall(a1, a2, a3, a4, a5, a6, nr);
}""", 1)
    open(p, "w").write(s)
p = src + "/other/mach/lkm.c"
s = open(p).read()
if "cntvct_el0" not in s:
    old = """	struct timespec ts;
	uint64_t out;
	
	clock_gettime(CLOCK_MONOTONIC, &ts);
"""
    assert s.count(old) == 1
    s = s.replace(old, """#if defined(__aarch64__)
	// (the commpage's user timebase: the counter plus its offset is the time in Apple's ticks)
	if (*(const volatile unsigned char*) 0xFFFFFC090ul == 1)
	{
		uint64_t counter;
		// (two statements: in a Mach-O assembler ';' begins a comment, and "isb; mrs" was an isb alone, the counter
		// never read, the clock a constant, and every timer of every daemon due at once)
		__asm__ volatile("isb" : : : "memory");
		__asm__ volatile("mrs %0, cntvct_el0" : "=r"(counter));
		return (uint64_t) ((unsigned __int128) (counter + *(const volatile uint64_t*) 0xFFFFFC088ul) * 125 / 3);
	}
#endif
""" + old, 1)
    open(p, "w").write(s)

# recvmsg's control messages. Linux's are bigger than a Mac's: the header is 16 bytes and not 12, and where a
# program asks for a datagram's destination (IP_RECVDSTADDR, 4 bytes) Linux is asked for IP_PKTINFO (12). The buffer
# Linux was given was the caller's size plus one header's difference, so Linux cut the message short (24 bytes of
# 28), the cut one was not known for what it was and was copied as it stood, 20 bytes into a buffer of 16: netbiosd's
# msghdr lay right behind its buffer, the pointer to the sender's name was 4 bytes of an address, and the name was
# written to nothing (the process ended, at every boot, and launchd started it again). Linux gets room for what it
# has to say, a message that does not fit the caller's size is left out (as on a Mac, which does not set MSG_CTRUNC
# for it either), and the length given back is what was written. tools/calls/recv-control.c
p = src + "/xnu_syscall/bsd/impl/network/recvmsg.c"
s = open(p).read()
if "room for what Linux" not in s:
    old = "		lmsg.msg_controllen = LINUX_CMSG_ALIGN(msg->msg_controllen + LINUX_BSD_CMSGHDR_SIZE_DIFFERENCE); // FIXME: there could be multiple control messages in a message\n"
    assert s.count(old) == 1
    s = s.replace(old, "		lmsg.msg_controllen = LINUX_CMSG_ALIGN(2 * (size_t) msg->msg_controllen + 64); // (room for what Linux has to say)\n", 1)
    old = '					// __simple_printf("Linux msg at %d -> BSD at %d\\n", lpos, bpos);\n'
    assert s.count(old) == 1
    s = s.replace(old, old + """					if (lnext->cmsg_len < sizeof(struct linux_cmsghdr))
						break;
					if (bpos + BSD_CMSG_LEN(lnext->cmsg_len - sizeof(struct linux_cmsghdr)) > bcap)
						break; // (the caller's buffer is full: a Mac says nothing of it either, MSG_CTRUNC neither)
""", 1)
    old = "				if (recvif || recvdst)\n					msg->msg_controllen = bpos;"
    assert s.count(old) == 1
    s = s.replace(old, "				msg->msg_controllen = bpos > bcap ? bcap : bpos;", 1)
    open(p, "w").write(s)

# A name that is not there, for one call. dyld asks at every start of every program whether each library of the
# shared cache has a file of its own (some 130 paths under /usr/lib/system that are not there), and a name that is
# missing cost six Linux calls: the whole path asked for, its directory asked for and closed, the name asked for,
# the directory's times for the list of its names, and then the program's own call. The list of a directory's
# names (above) now remembers the path it was listed under, which is the directory's own, with no link in it. A
# path whose directory, as written, is such a path and still has the identity and times it was listed with, and
# whose last name is not among its names, is answered at once: one stat of the directory.
p = src + "/linux_premigration/vchroot_userspace.c"
s = open(p).read()
if "names_absent" not in s:
    old = "	unsigned int hashes[1024];\n};\n"
    assert s.count(old) == 1
    s = s.replace(old, "	unsigned int hashes[1024];\n	char path[224]; // (the directory's own path, as it was listed; empty: too long to keep)\n};\n", 1)
    old = "	d->ino = 0;\n	d->count = 0;\n"
    assert s.count(old) == 1
    s = s.replace(old, old + "	d->path[0] = 0;\n", 1)
    old = "		d->ino = st.st_ino;\n	}\n	__atomic_store_n(&names_lock, 0, __ATOMIC_RELEASE);\n	return found == -2 ? 0 : found;\n}\n"
    assert s.count(old) == 1
    s = s.replace(old, """		d->ino = st.st_ino;
		if (strlen(dir) < sizeof(d->path))
			strcpy(d->path, dir);
	}
	__atomic_store_n(&names_lock, 0, __ATOMIC_RELEASE);
	return found == -2 ? 0 : found;
}

// Is the last name of an absolute path, plainly written, known not to be in its directory? Then the walk's answer
// is the path as written, with its last part unknown, as the walk itself would leave it.
static bool names_absent(const char* input, struct context* ctxt)
{
	if (*input != '/' || ctxt->symlink_depth != 0)
		return false;
	int length = 0, slash = -1;
	for (; input[length]; length++)
		if (input[length] == '/')
		{
			const char* next = input + length + 1;
			if (*next == '/' || *next == 0 || (next[0] == '.' && (next[1] == '/' || next[1] == 0
				|| (next[1] == '.' && (next[2] == '/' || next[2] == 0)))))
				return false;
			slash = length;
		}
	if (slash <= 0 || length > 1000 || strncasecmp_l(input, EXIT_PATH, sizeof(EXIT_PATH) - 1, LC_C_LOCALE) == 0)
		return false;
	char dir[224];
	const int root = ctxt->current_root_len;
	if (root + slash >= (int) sizeof(dir))
		return false;
	memcpy(dir, ctxt->current_root, root);
	memcpy(dir + root, input, slash);
	dir[root + slash] = 0;
	bool ascii = true;
	const unsigned int wanted = names_hash(input + slash + 1, &ascii);
	if (!ascii || __atomic_exchange_n(&names_lock, 1, __ATOMIC_ACQUIRE))
		return false;
	bool absent = false;
	for (int i = 0; i < 24; i++)
	{
		const struct names_dir* d = &names_dirs[i];
		if (d->ino == 0 || strcmp(d->path, dir) != 0)
			continue;
		stat_t st;
		if (LINUX_SYSCALL(__NR_newfstatat, LINUX_AT_FDCWD, dir, &st, 0) == 0 && st.st_ino == d->ino && st.st_dev == d->dev
			&& st.st_mtime == d->mtime && st.st_mtime_nsec == d->mtime_nsec)
		{
			absent = true;
			for (unsigned int j = 0; j < d->count; j++)
				if (d->hashes[j] == wanted)
				{
					absent = false;
					break;
				}
		}
		break;
	}
	__atomic_store_n(&names_lock, 0, __ATOMIC_RELEASE);
	if (!absent)
		return false;
	memcpy(ctxt->current_path, dir, root + slash);
	strcpy(ctxt->current_path + root + slash, input + slash);
	ctxt->current_path_len = root + length;
	ctxt->unknown_component = true;
	return true;
}
""", 1)
    old = "	if (!ctxt->unknown_component)\n	{\n		if (walk_whole(input_path, ctxt))\n			return 0;\n		input_path = walk_ahead(input_path, ctxt);\n	}\n"
    assert s.count(old) == 1
    s = s.replace(old, "	if (!ctxt->unknown_component)\n	{\n		if (names_absent(input_path, ctxt))\n			return 0;\n		if (walk_whole(input_path, ctxt))\n			return 0;\n		input_path = walk_ahead(input_path, ctxt);\n	}\n", 1)
    open(p, "w").write(s)

# A list of names is only kept for a directory on the root's own file system. What makes a kept list safe is that the
# directory had not changed for more than a second when it was listed, by this system's clock: a later change then
# gives it a time it did not have, and the list is dropped. A directory on another file system (a mount of the
# host's, a network's) may be stamped by another clock, one that runs behind: a change a millisecond old could look
# seconds old there, and a second change in the same tick of that clock would leave the time as the list knows it.
p = src + "/linux_premigration/vchroot_userspace.c"
s = open(p).read()
if "names_own_device" not in s:
    old = "	bool keep = (unsigned long long) now.tv_sec > st.st_mtime + 1;\n"
    assert s.count(old) == 1
    s = s.replace(old, """	// (unchanged for more than a second when it is listed, and on the root's own file system: see names_own_device)
	bool keep = (unsigned long long) now.tv_sec > st.st_mtime + 1 && names_own_device(st.st_dev);
""", 1)
    old = "static unsigned int names_hash(const char* name, bool* ascii)\n"
    assert s.count(old) == 1
    s = s.replace(old, """// Is a device the one the root is on? (Its times are then this system's clock's.)
static bool names_own_device(unsigned long long dev)
{
	static unsigned long long own;
	static int known; // 1: yes, -1: it could not be asked
	if (!known)
	{
		stat_t st;
		if (prefix_path_len > 0 && LINUX_SYSCALL(__NR_newfstatat, LINUX_AT_FDCWD, prefix_path, &st, 0) == 0)
		{
			own = st.st_dev;
			known = 1;
		}
		else
			known = -1;
	}
	return known == 1 && dev == own;
}

""" + old, 1)
    open(p, "w").write(s)

# Fewer round trips to the server at a start, the first two kinds (a start of /usr/bin/true made 92):
# - The system's configuration (what System Integrity Protection allows) was fetched at every csrctl call, seven a
#   start (dyld's, libSystem's). It does not change while a system is up: fetched once a process.
# - The emulation's own notes ("dtype for fd 3 -> ...", "execve expand ...", "darling_sigexc_self()") each went to
#   the server, which read the text out of the process's memory and, unless its log is set to show them, dropped it.
#   They are not sent unless they are wanted: __darling_kprintf_on, which applehost sets where the root has the
#   switch applehost-kprintf (show them with DSERVER_LOG_CATEGORIES=kprintf DSERVER_LOG_LEVEL=info in boot.sh).
p = src + "/xnu_syscall/bsd/impl/misc/csrctl.c"
s = open(p).read()
if "config_known" not in s:
    old = """	dserver_system_config_t system_config;
	int ret = dserver_rpc_get_system_config(&system_config, sizeof(system_config));
	if (ret < 0)
		return errno_linux_to_bsd(ret);
	*config = system_config.csr_active_config;
	return 0;
"""
    assert s.count(old) == 1
    s = s.replace(old, """	static uint32_t known_config;
	static int config_known;
	if (!__atomic_load_n(&config_known, __ATOMIC_ACQUIRE))
	{
		dserver_system_config_t system_config;
		int ret = dserver_rpc_get_system_config(&system_config, sizeof(system_config));
		if (ret < 0)
			return errno_linux_to_bsd(ret);
		known_config = system_config.csr_active_config;
		__atomic_store_n(&config_known, 1, __ATOMIC_RELEASE);
	}
	*config = known_config;
	return 0;
""", 1)
    open(p, "w").write(s)
p = src + "/common/simple.c"
s = open(p).read()
if "__darling_kprintf_on" not in s:
    old = "void __simple_vkprintf(const char* format, va_list args)\n{\n	char buffer[512];\n"
    assert s.count(old) == 1
    s = s.replace(old, "void __simple_vkprintf(const char* format, va_list args)\n{\n	if (!__darling_kprintf_on)\n		return;\n	char buffer[512];\n", 1)
    # (defined at the end, where no other change to this file looks: one that is put before __simple_kprintf breaks
    # the check above of what __simple_printf writes, the next time this runs)
    s += "\n__attribute__ ((visibility (\"default\")))\nint __darling_kprintf_on = 0; // (the emulation's notes go to the server only when this is set)\n"
    old = "#include <darlingserver/rpc.h>\n"
    assert s.count(old) == 1
    s = s.replace(old, old + "extern int __darling_kprintf_on;\n", 1)
    open(p, "w").write(s)

# - What a process asks the server about itself: whether it is 64-bit (it is: three times a start) and where its
#   program is (three times a start: csops and proc_info, for dyld and libSystem). The first is answered here; the
#   second is kept from the first answer. Only once applehost says the process is set up (__darling_self_known, set
#   where it hands over to dyld: mldr names the program to the server before that), and only for the process's own
#   pid; a fork's child has its parent's program until it execs, which starts afresh.
p = src + "/common/simple.c"
s = open(p).read()
if "__darling_self_known" not in s:
    s += """

__attribute__ ((visibility ("default")))
int __darling_self_known = 0; // (set by applehost once the process is what it will be)

int __darling_own_task_is_64_bit(int pid, bool* is_64_bit)
{
	if (__darling_self_known && pid == (int) LINUX_SYSCALL0(__NR_getpid))
	{
		*is_64_bit = true;
		return 0;
	}
	return dserver_rpc_task_is_64_bit(pid, is_64_bit);
}

int __darling_own_executable_path(int pid, char* buffer, uint64_t size, uint64_t* length)
{
	static char path[1024];
	static unsigned long long path_length;
	static int kept, lock;
	if (!__darling_self_known || pid != (int) LINUX_SYSCALL0(__NR_getpid))
		return dserver_rpc_get_executable_path(pid, buffer, size, length);
	if (__atomic_load_n(&kept, __ATOMIC_ACQUIRE) && path_length < size)
	{
		for (unsigned long long i = 0; i <= path_length; i++)
			buffer[i] = path[i];
		if (length)
			*length = path_length;
		return 0;
	}
	uint64_t full = 0;
	int result = dserver_rpc_get_executable_path(pid, buffer, size, &full);
	if (length)
		*length = full;
	if (result == 0 && full < sizeof(path) && full < size && !__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE))
	{
		if (!kept)
		{
			for (unsigned long long i = 0; i < full; i++)
				path[i] = buffer[i];
			path[full] = 0;
			path_length = full;
			__atomic_store_n(&kept, 1, __ATOMIC_RELEASE);
		}
		__atomic_store_n(&lock, 0, __ATOMIC_RELEASE);
	}
	return result;
}
"""
    open(p, "w").write(s)
for name in ("xnu_syscall/bsd/impl/misc/csops.c", "xnu_syscall/bsd/impl/misc/proc_info.c", "xnu_syscall/bsd/helper/misc/sysctl_proc.c",
             "xnu_syscall/bsd/helper/misc/sysctl_sysctl.c"):
    p = src + "/" + name
    s = open(p).read()
    if "__darling_own_" not in s:
        n = s.count("dserver_rpc_task_is_64_bit(") + s.count("dserver_rpc_get_executable_path(")
        assert n >= 1, name
        s = s.replace("dserver_rpc_task_is_64_bit(", "__darling_own_task_is_64_bit(").replace("dserver_rpc_get_executable_path(", "__darling_own_executable_path(")
        old = "#include <darlingserver/rpc.h>\n"
        assert s.count(old) >= 1, name
        s = s.replace(old, old + "extern int __darling_own_task_is_64_bit(int pid, bool* is_64_bit);\nextern int __darling_own_executable_path(int pid, char* buffer, uint64_t size, uint64_t* length);\n", 1)
        open(p, "w").write(s)

# A set-user-ID (set-group-ID) program runs with its file's owner (group) as its effective user (group), as on a Mac:
# sudo, su, login. The emulation ignored the bits, so a user's `sudo` ran as that user and refused ("sudo must be
# owned by uid 0 and have the setuid bit set"). At execve (posix_spawn comes here too), a Mach-O with the bit gives
# the server the new effective ID before the exec, and the old one back if the exec fails. Scripts' bits are ignored,
# as on a Mac. The caller's real IDs stay the real ones: the server keeps them through the exec (install.sh, real_ids).
p = src + "/xnu_syscall/bsd/impl/process/execve.c"
s = open(p).read()
if "set-user-ID" not in s:
    old = "#include <darlingserver/rpc.h>\n"
    assert s.count(old) == 1
    s = s.replace(old, old + "#include <darling/emulation/conversion/stat/common.h>\n#include <darling/emulation/xnu_syscall/bsd/impl/unistd/getuid.h>\n", 1)
    old = "	// let xtrace inject itself into the execve, if necessary\n"
    assert s.count(old) == 1
    s = s.replace(old, """	// a set-user-ID or set-group-ID program (a Mach-O; a script's bits are ignored, as on a Mac) runs with its file's
	// owner or group as the effective one: the server is told before the exec, and told back if it fails
	int32_t setid_euid = -1, setid_egid = -1, setid_real_uid = -1, setid_real_gid = -1;
	bool setid = false;
	if (is_macho) {
		struct linux_stat st;
		if (LINUX_SYSCALL(__NR_newfstatat, LINUX_AT_FDCWD, vc.path, &st, 0) == 0 && (st.st_mode & 06000)) {
			__getuidgid(&setid_euid, &setid_egid);
			__getrealids(&setid_real_uid, &setid_real_gid);
			int32_t new_uid = (st.st_mode & 04000) && (int32_t) st.st_uid != setid_euid ? (int32_t) st.st_uid : -1;
			int32_t new_gid = (st.st_mode & 02000) && (int32_t) st.st_gid != setid_egid ? (int32_t) st.st_gid : -1;
			if ((new_uid != -1 || new_gid != -1) && __setuidgid(new_uid, new_gid) == 0) {
				setid = true;
				// the caller's real IDs stay the real ones (the server keeps them through the exec)
				int32_t real_uid = setid_real_uid != -1 ? setid_real_uid : setid_euid;
				int32_t real_gid = setid_real_gid != -1 ? setid_real_gid : setid_egid;
				int32_t euid = new_uid != -1 ? new_uid : setid_euid;
				int32_t egid = new_gid != -1 ? new_gid : setid_egid;
				__setrealids(real_uid != euid ? real_uid : -1, real_gid != egid ? real_gid : -1);
			}
		}
	}

""" + old, 1)
    old = "	// the execve failed; write to the write end of the pipe.\n"
    assert s.count(old) == 1
    s = s.replace(old, "	// (a set-user-ID program's IDs go back)\n	if (setid) {\n		__setuidgid(setid_euid, setid_egid);\n		__setrealids(setid_real_uid, setid_real_gid);\n	}\n\n" + old, 1)
    open(p, "w").write(s)

# A set-user-ID program's IDs are not taken, as on a Mac (XNU's exec), by a traced process (a debugger attached to it
# must not gain them) or from a file on a nosuid mount: the exec runs without the ID change.
p = src + "/xnu_syscall/bsd/impl/process/execve.c"
s = open(p).read()
if "ST_NOSUID" not in s:
    old = "		if (LINUX_SYSCALL(__NR_newfstatat, LINUX_AT_FDCWD, vc.path, &st, 0) == 0 && (st.st_mode & 06000)) {\n"
    assert s.count(old) == 1, "execve.c: the set-user-ID check is not as expected"
    s = s.replace(old, """		struct linux_statfs64 sfs;
		int32_t tracer = 0;
		if (LINUX_SYSCALL(__NR_newfstatat, LINUX_AT_FDCWD, vc.path, &st, 0) == 0 && (st.st_mode & 06000)
			// (not for a traced process, nor from a nosuid mount)
			&& !(LINUX_SYSCALL(__NR_statfs, vc.path, &sfs) == 0 && (sfs.f_flags & 0x0002 /* ST_NOSUID */))
			&& dserver_rpc_get_tracer(&tracer) == 0 && tracer == 0) {
""", 1)
    open(p, "w").write(s)

# A thread's entry in the table of TSD bases (arm64: the emulation finds a thread's TSD by its Linux thread pointer in
# a table of 1024) is given back when the thread ends. None was: a process that had seen 1024 thread pointers in its
# life had a full table, and its next threads found no TSD of their own but the zero page every such thread shares
# (pthread_self 0, so their cancellation slot at 0x738, and one psynch record for all of them). Bazel's server, its
# threads coming and going on glibc's stacks, had 770 entries 373 s into its life (79 threads alive) and crashed at
# 1104 s, in pthread_cond_signal: SIGSEGV at 0x738 in the emulation's shim_uthread_is_cancelled (a waiter's
# cancellation slot). An entry given back is marked, so that a search goes past it and a new thread may take it; the
# table is four times larger too. Called by bsdthread_terminate, every thread's last call (workqueue threads too),
# with signals blocked (psynch_inproc_thread_exit) and nothing after it that reads the TSD.
p = src + "/xnu_syscall/machdep/impl/tls.c"
s = open(p).read()
if "sys_thread_clear_tsd_base" not in s:
    old = "#define TSD_TABLE_BITS 10\n"
    assert s.count(old) == 1
    s = s.replace(old, "#define TSD_TABLE_BITS 12\n/* an entry whose thread has ended: a search goes past it, a new thread may take it */\n#define TSD_GIVEN_BACK (-1L)\n", 1)
    old = "#define TSD_TABLE_SIZE (1u << TSD_TABLE_BITS)  /* 1024; > expected max thread count */\n"
    assert s.count(old) == 1
    s = s.replace(old, "#define TSD_TABLE_SIZE (1u << TSD_TABLE_BITS)  /* 4096: threads alive at once */\n", 1)
    import re
    m = re.search(r"static void tsd_set\(long tid, void\* base\)\n\{\n.*?behavior is undefined here\. \*/\n\}\n", s, re.S)
    assert m, "tsd_set"
    s = s[:m.start()] + """static void tsd_set(long tid, void* base)
{
	unsigned int i = tsd_hash(tid);
	/* the thread's own entry, if it has one */
	for (unsigned int step = 0; step < TSD_TABLE_SIZE; step++)
	{
		struct tsd_entry* e = &tsd_table[(i + step) & (TSD_TABLE_SIZE - 1)];
		long entry_tid = e->tid;
		if (entry_tid == tid)
		{
			e->base = base;
			return;
		}
		if (entry_tid == 0)
			break;
	}
	/* else the first entry that is free or given back */
	for (unsigned int step = 0; step < TSD_TABLE_SIZE; step++)
	{
		struct tsd_entry* e = &tsd_table[(i + step) & (TSD_TABLE_SIZE - 1)];
		long entry_tid = e->tid;
		if ((entry_tid == 0 || entry_tid == TSD_GIVEN_BACK) && __sync_bool_compare_and_swap(&e->tid, entry_tid, tid))
		{
			e->base = base;
			return;
		}
	}
	/* Table full: more threads alive at once than it has entries. */
}

/* The calling thread's entry goes back (bsdthread_terminate: the thread's last call). Its base first, then the
 * mark, so that a new thread that takes the entry finds no base until it has set its own. */
void sys_thread_clear_tsd_base(void)
{
	long tid = current_tid();
	unsigned int i = tsd_hash(tid);
	publish_native_tsd_slot((void*) 0);
	for (unsigned int step = 0; step < TSD_TABLE_SIZE; step++)
	{
		struct tsd_entry* e = &tsd_table[(i + step) & (TSD_TABLE_SIZE - 1)];
		long entry_tid = e->tid;
		if (entry_tid == tid)
		{
			e->base = (void*) 0;
			__atomic_store_n(&e->tid, TSD_GIVEN_BACK, __ATOMIC_RELEASE);
			return;
		}
		if (entry_tid == 0)
			return;
	}
}
""" + s[m.end():]
    open(p, "w").write(s)

p = src + "/xnu_syscall/bsd/impl/bsdthread/bsdthread_terminate.c"
s = open(p).read()
if "sys_thread_clear_tsd_base" not in s:
    old = "	return __darling_thread_terminate(stackaddr, freesize, pthread_obj_size);\n"
    assert s.count(old) == 1
    s = s.replace(old, """#if defined(__aarch64__)
	// (juicebox) the thread's entry in the table of TSD bases goes back: nothing from here on reads the TSD
	extern void sys_thread_clear_tsd_base(void);
	sys_thread_clear_tsd_base();
#endif
""" + old, 1)
# A thread's port name goes when the thread ends, as on a Mac: XNU's bsdthread_terminate gives back the send right a
# thread is given at its start, and the kernel side holds one more of its own (applehost's kernel_identity). Kept,
# every thread that ended left its name behind, and a process that had made some hundreds of thousands of threads
# started new ones without a port (tools/threads/thread-ports.c). The emulation's bsdthread_terminate calls applehost
# for it last, after the rest of the thread's exit (psynch, the joiner's semaphore, the guard table) and before the
# thread's entry in the table of TSD bases goes and the thread checks out: as late as XNU does it, so that the name,
# free again, can't be another right's while the thread is still on its way out.
p = src + "/xnu_syscall/bsd/impl/bsdthread/bsdthread_terminate.c"
s = open(p).read()
if "__darling_thread_ports_hook" not in s:
    old = "extern void _xtrace_thread_exit(void);\n"
    assert s.count(old) == 1
    s = s.replace(old, old + "\n// (juicebox) applehost's: the ending thread's port name given back (bsdthread_terminate's `port`)\nvoid (*__darling_thread_ports_hook)(int port) = 0;\n", 1)
    call = "	// (juicebox) the thread's port name goes, as XNU's bsdthread_terminate gives it back\n	if (__darling_thread_ports_hook)\n		__darling_thread_ports_hook(port);\n"
    tsd = "#if defined(__aarch64__)\n	// (juicebox) the thread's entry in the table of TSD bases goes back"
    old = "	return __darling_thread_terminate(stackaddr, freesize, pthread_obj_size);\n"
    assert s.count(old) == 1
    anchor = tsd if tsd in s else old
    s = s.replace(anchor, call + anchor, 1)
    open(p, "w").write(s)

p = src + "/xnu_syscall/bsd/bsd_syscall_table.c"
s = open(p).read()
if "thread_ports" not in s and "__darling_applehost_interface" in s:
    old = "	int (*get_tracer)(int*);\n};"
    assert s.count(old) == 1
    s = s.replace(old, "	int (*get_tracer)(int*);\n	void (**thread_ports)(int);\n};", 1)
    old = "		&dserver_rpc_get_tracer,\n	};"
    assert s.count(old) == 1
    s = s.replace(old, "		&dserver_rpc_get_tracer,\n		&__darling_thread_ports_hook,\n	};", 1)
    old = "extern int dserver_rpc_get_tracer(int*);\n"
    assert old in s
    s = s.replace(old, old + "extern void (*__darling_thread_ports_hook)(int);\n", 1)
    open(p, "w").write(s)
