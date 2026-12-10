#!/bin/bash
# Puts applehost into a patched Darling checkout (setup-arm64.sh's ~/darling) and rebuilds its dyld.
#   install.sh [darling checkout]
set -e
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
D=${1:-$HOME/darling}
DYLD=$D/src/external/dyld
EMU=$D/src/external/xnu/darling/src/libsystem_kernel/emulation
# (an earlier applehost was part of Darling's dyld: out of it again)
rm -f "$DYLD/darling/src/applehost.c"
sed -i '/darling\/src\/applehost.c/d' "$DYLD/CMakeLists.txt"
python3 - "$DYLD/src" <<'PY'
import sys
d = sys.argv[1]
p = d + "/dyldInitialization.cpp"
s = open(p).read()
s = s.replace('extern "C" void darling_apple_host(const void* program, const char** argv);\n', '')
s = s.replace("\t// a program of Apple's macOS itself, in a root with a baked dyld cache: Apple's dyld loads it (never returns)\n\tdarling_apple_host(appsMachHeader, argv);\n", '')
# a program loaded above 2^46 (applehost: the kernel side of an Apple program) keeps its dylibs there too, out of the
# low addresses the Apple program's own images and memory take
if "gDarlingDylibArenaBase" not in s:
    old = "#ifdef DARLING\n\tsigexc_setup();\n#endif\n"
    assert old in s
    s = s.replace(old, "#ifdef DARLING\n\tsigexc_setup();\n#if defined(__arm64__)\n\tif ((uintptr_t)appsMachHeader >= 0x400000000000ULL)\n\t\tgDarlingDylibArenaBase = 0x480000000000ULL;\n#endif\n#endif\n", 1)
    s = s.replace('extern "C" void sigexc_setup(void);\n', 'extern "C" void sigexc_setup(void);\nextern "C" uintptr_t gDarlingDylibArenaBase;\n', 1)
open(p, "w").write(s)
p = d + "/ImageLoaderMachO.cpp"
s = open(p).read()
# (set on first use, not by a dynamic initializer: that would take a C++ guard, which dyld cannot this early)
lazy = "	static uintptr_t fgDarlingNextDylibAddr = 0;\n	if ( fgDarlingNextDylibAddr == 0 )\n		fgDarlingNextDylibAddr = gDarlingDylibArenaBase;"
s = s.replace("	static uintptr_t fgDarlingNextDylibAddr = gDarlingDylibArenaBase;", lazy)
if "gDarlingDylibArenaBase" not in s:
    old = "	static uintptr_t fgDarlingNextDylibAddr = DARLING_DYLIB_ARENA_BASE;"
    assert old in s
    s = s.replace(old, lazy, 1)
    old = '#include "DarlingDylibArena.h"'
    assert old in s
    s = s.replace(old, old + '\nextern "C" { uintptr_t gDarlingDylibArenaBase = DARLING_DYLIB_ARENA_BASE; }', 1)
open(p, "w").write(s)
PY
# the size of the BSD table, which only its own file knows
grep -q __applehost_bsd_syscall_count "$EMU/src/xnu_syscall/bsd/bsd_syscall_table.c" || cat >> "$EMU/src/xnu_syscall/bsd/bsd_syscall_table.c" <<'C'

// applehost (dyld) dispatches Apple's own system calls through the table
unsigned long __applehost_bsd_syscall_count(void)
{
	return sizeof(__bsd_syscall_table) / sizeof(__bsd_syscall_table[0]);
}
C
# darlingserver: DARLING_LOWER_PATH, the prefix's lower layer (Apple's system volume) where it is not Darling's own tree
grep -q DARLING_LOWER_PATH "$D/src/startup/launcher-env.c" || sed -i 's|^\t"DSERVER_INIT",$|\t"DSERVER_INIT",\n\t"DARLING_LOWER_PATH",\n\t"DSERVER_INIT_LOG",\n\t"APPLEHOST_VERBOSE",|' "$D/src/startup/launcher-env.c"
# DSERVER_INIT_LOG: where the first process's output goes (a file of the host), instead of nowhere
grep -q DSERVER_INIT_LOG "$D/src/external/darlingserver/src/darlingserver.cpp" || python3 - "$D/src/external/darlingserver/src/darlingserver.cpp" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = """	dup2(fd, STDIN_FILENO);
	dup2(fd, STDOUT_FILENO);
	dup2(fd, STDERR_FILENO);
"""
assert old in s
s = s.replace(old, """	dup2(fd, STDIN_FILENO);
	const char* log = getenv("DSERVER_INIT_LOG");
	int out = (log && log[0] == '/') ? open(log, O_WRONLY | O_CREAT | O_APPEND, 0644) : -1;
	dup2(out >= 0 ? out : fd, STDOUT_FILENO);
	dup2(out >= 0 ? out : fd, STDERR_FILENO);
	if (out > STDERR_FILENO)
		close(out);
""", 1)
open(p, 'w').write(s)
PY
grep -q DARLING_LOWER_PATH "$D/src/external/darlingserver/src/darlingserver.cpp" || python3 - "$D/src/external/darlingserver/src/darlingserver.cpp" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
n = s.count('"lowerdir=" + DarlingServer::Config::libexecPath()')
assert n >= 1
s = s.replace('"lowerdir=" + DarlingServer::Config::libexecPath()', '"lowerdir=" + lowerPath()')
s = s.replace('optionPathsArePlain({ DarlingServer::Config::libexecPath(),', 'optionPathsArePlain({ lowerPath(),')
anchor = "static FsMode resolveFsMode("
assert anchor in s
s = s.replace(anchor, """// The prefix's lower layer: Darling's own tree, or (DARLING_LOWER_PATH) another root, such as Apple's system volume
static std::string lowerPath() {
	const char* lower = getenv("DARLING_LOWER_PATH");
	return (lower && lower[0] == '/') ? std::string(lower) : DarlingServer::Config::libexecPath();
}

""" + anchor, 1)
open(p, 'w').write(s)
PY
# darlingserver: the container's processes get Linux's bottom-up address layout, so that what Linux places itself
# (memory darlingserver maps into a process, out-of-line message data, native libraries) is below macOS's 47-bit limit
# for user addresses, not at 0xffff...: Apple's malloc packs pointers into fewer bits and refuses those.
grep -q ADDR_COMPAT_LAYOUT "$D/src/external/darlingserver/src/darlingserver.cpp" || python3 - "$D/src/external/darlingserver/src/darlingserver.cpp" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = "	detachStdio();\n	std::string mldrPath = DarlingServer::Config::defaultMldrPath();"
assert old in s
s = s.replace(old, """	// inherited by every process of the container
	personality(personality(0xffffffff) | ADDR_COMPAT_LAYOUT);
""" + old, 1)
s = s.replace("#include <", "#include <sys/personality.h>\n#include <", 1)
open(p, 'w').write(s)
PY
# the emulation: applehost's interface to it, and its signal handlers' hooks
python3 "$HERE/patch-kernel.py" "$EMU/src"
# mldr: the commpage's read-only page (macOS 14 and later read the page sizes and other fixed fields from a second
# page, 32K below the first), and the main thread's stack below it instead of over it. (Each file is checked for its
# own change: with only commpage.c asked, an mldr.c put back by itself kept its stack over the read-only page, and no
# program started: "Failed to allocate stack of 65536 bytes: 17 (File exists)".)
{ grep -q "read-only commpage" "$D/src/startup/mldr/commpage.c" && grep -q "below the read-only commpage" "$D/src/startup/mldr/mldr.c"; } || python3 - "$D/src/startup/mldr" <<'PY'
import sys
d = sys.argv[1]
p = d + "/commpage.c"
s = open(p).read()
old = """	// The commpage is only written here; guest code only reads it. Darling"""
assert "read-only commpage" in s or old in s
if "read-only commpage" not in s:
  s = s.replace(old, """#if defined(__aarch64__)
	if (_64bit)
	{
		// the read-only commpage: the same fields at the same offsets (the page shifts above all), at 0xFFFFF4000
		*(uint16_t*)CGET(_COMM_PAGE_START_ADDRESS + 0x026) = 64; // cache line size
		*(uint8_t*)CGET(_COMM_PAGE_START_ADDRESS + 0x02F) = 1;   // CPU clusters
		void* ro = mmap((void*)0xFFFFF4000UL, 0x4000, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE, -1, 0);
		if (ro == (void*)0xFFFFF4000UL)
		{
			memcpy(ro, commpage, length < 0x4000 ? length : 0x4000);
			mprotect(ro, 0x4000, PROT_READ);
		}
		else
			fprintf(stderr, "Cannot mmap the read-only commpage: %s\\n", strerror(errno));
	}
#endif
""" + old, 1)
  open(p, "w").write(s)
p = d + "/mldr.c"
s = open(p).read()
old = """#if __x86_64__ || __aarch64__
	lr->stack_top = commpage_address(true);"""
assert "below the read-only commpage" in s or old in s
if "below the read-only commpage" not in s:
  s = s.replace(old, """#if __aarch64__
	lr->stack_top = 0xFFFFF4000UL; // below the read-only commpage
#elif __x86_64__
	lr->stack_top = commpage_address(true);""", 1)
  open(p, "w").write(s)
PY
# mldr: mach_absolute_time without a system call. Apple's mach_absolute_time reads the commpage's "user timebase"
# byte: with 0 there it asks the kernel (trap -3, which here is a seccomp trap, a signal, applehost's handler and a
# sigreturn: microseconds), with 1 it reads the CPU's counter itself and adds the commpage's offset, as it does on
# every Mac. Programs read the clock all the time (malloc's when it gives memory back, clang's and Swift's timers):
# in a profile of Visor's SwiftSyntax compiling, the clock trap was swift-frontend's most frequent trap by far. The
# counter is the Mac's own 24 MHz one (checked: without that frequency the byte stays 0), and the emulation's mach
# time is Linux's CLOCK_MONOTONIC in Apple's ticks (applehost.c, apple_ticks), so the offset is the difference of
# the two, taken as the process starts; mach_continuous_time is that plus the commpage's other base, which stays 0.
# (Linux steers CLOCK_MONOTONIC when a time daemon tells it to, the counter not: none runs in a container, where
# adjtimex says frequency 0. With one, a process's clock would drift from the kernel side's by that steering.)
grep -q "user timebase" "$D/src/startup/mldr/commpage.c" || python3 - "$D/src/startup/mldr/commpage.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = "		// the read-only commpage: the same fields at the same offsets"
assert s.count(old) == 1
s = s.replace(old, """		// the user timebase: mach_absolute_time is the counter plus this offset, with no call
		uint64_t frequency;
		__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
		if (frequency == 24000000)
		{
			uint64_t narrowest = ~0ull, offset = 0;
			for (int i = 0; i < 4; i++)
			{
				struct timespec now;
				uint64_t before, after;
				__asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(before));
				clock_gettime(CLOCK_MONOTONIC, &now);
				__asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(after));
				if (after - before < narrowest)
				{
					narrowest = after - before;
					uint64_t ns = (uint64_t) now.tv_sec * 1000000000ull + (uint64_t) now.tv_nsec;
					offset = (uint64_t) ((unsigned __int128) ns * 3 / 125) - (before + (after - before) / 2);
				}
			}
			*(uint64_t*)CGET(_COMM_PAGE_START_ADDRESS + 0x088) = offset; // _COMM_PAGE_TIMEBASE_OFFSET
			*(uint8_t*)CGET(_COMM_PAGE_START_ADDRESS + 0x090) = 1;       // _COMM_PAGE_USER_TIMEBASE: USER_TIMEBASE_SPEC
		}
""" + old, 1)
if "#include <time.h>" not in s:
    s = "#include <time.h>\n" + s
open(p, "w").write(s)
PY
# mldr: where each thread's rseq area is, for the kernel side's getcpu (patch-kernel.py). glibc registers one for every
# thread, at __rseq_offset from the thread pointer; Linux keeps the CPU the thread runs on in it. In a corner of the
# commpage nothing of Apple's reads (0xFE0, with a mark beside it).
grep -q "rseq" "$D/src/startup/mldr/commpage.c" || python3 - "$D/src/startup/mldr/commpage.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = "		// the read-only commpage: the same fields at the same offsets"
assert s.count(old) == 1
s = s.replace(old, """		{
			extern const ptrdiff_t __rseq_offset;
			extern const unsigned int __rseq_size;
			if (__rseq_size >= 20)
			{
				*(int64_t*)CGET(_COMM_PAGE_START_ADDRESS + 0xFE0) = __rseq_offset;
				*(uint64_t*)CGET(_COMM_PAGE_START_ADDRESS + 0xFE8) = 0x7273657120757063ull; // "cpu qesr"
			}
		}
""" + old, 1)
if "#include <stddef.h>" not in s:
    s = "#include <stddef.h>\n" + s
open(p, "w").write(s)
PY
# darlingserver: no native lock across a microthread suspend (darlingserver/lockcheck.cpp says why). A process's
# check-in held its lock across the emulation's task, thread and semaphore creation and destruction at an exec, and a
# fork child's held its parent's across raising the parent's fork-wait semaphore: with more than one worker the boot
# deadlocked at its first process (docs/per-processor-server.md). Both now do the emulation's part without the lock.
# The check itself is a debug build: cmake -DJUICEBOX_LOCKCHECK=ON in the build directory, then ninja darlingserver.
cp "$HERE/darlingserver/lockcheck.cpp" "$D/src/external/darlingserver/src/juicebox-lockcheck.cpp"
python3 - "$D/src/external/darlingserver" <<'PY'
import sys
d = sys.argv[1]
OLD_EXEC = "\t\t// replace the old task with a new task that inherits from it\n\t\tauto oldTask = _dtapeTask;\n\t\tauto newTask = dtape_task_create(oldTask, _nspid, this, static_cast<dserver_rpc_architecture_t>(_architecture));\n\t\t_dtapeTask = newTask;\n\n\t\t// now replace the main thread's duct-taped thread with a new one\n\t\tauto oldThread = mainThread->_dtapeThread;\n\t\tauto newThread = dtape_thread_create(_dtapeTask, mainThread->_nstid, mainThread.get());\n\t\tmainThread->_dtapeThread = newThread;\n\n\t\t// the cancel flag's TSD slot belonged to the old image;\n\t\t// the new image registers its own when its libpthread initializes\n\t\tmainThread->_cancelMarkedAddress = 0;\n\n\t\t// the loader reports the new image's UUID once it has parsed the image\n\t\t_executableUuid = {};\n\n\t\t// destroy the main thread's old S2C semaphores\n\t\tdtape_semaphore_destroy(mainThread->_s2cPerformSempahore);\n\t\tmainThread->_s2cPerformSempahore = nullptr;\n\t\tdtape_semaphore_destroy(mainThread->_s2cReplySempahore);\n\t\tmainThread->_s2cReplySempahore = nullptr;\n\t\tdtape_semaphore_destroy(mainThread->_s2cInterruptEnterSemaphore);\n\t\tmainThread->_s2cInterruptEnterSemaphore = nullptr;\n\t\tdtape_semaphore_destroy(mainThread->_s2cInterruptExitSemaphore);\n\t\tmainThread->_s2cInterruptExitSemaphore = nullptr;\n\n\t\t// destroy the fork-wait semaphore\n\t\tdtape_semaphore_destroy(_dtapeForkWaitSemaphore);\n\t\t_dtapeForkWaitSemaphore = nullptr;\n\n\t\t// release the main thread's old duct-taped thread\n\t\tdtape_thread_release(oldThread);\n\n\t\t// release the old task\n\t\tdtape_task_release(oldTask);\n\n\t\t// create a new fork-wait semaphore for the new task\n\t\t_dtapeForkWaitSemaphore = dtape_semaphore_create(_dtapeTask, 0);\n\n\t\t// create new S2C semaphores for the main thread\n\t\tmainThread->_s2cPerformSempahore = dtape_semaphore_create(_dtapeTask, 1);\n\t\tmainThread->_s2cReplySempahore = dtape_semaphore_create(_dtapeTask, 0);\n\t\tmainThread->_s2cInterruptEnterSemaphore = dtape_semaphore_create(_dtapeTask, 0);\n\t\tmainThread->_s2cInterruptExitSemaphore = dtape_semaphore_create(_dtapeTask, 0);\n"
NEW_EXEC = "\t\t// (juicebox) the emulation's part is done without this process's lock: creating and destroying tasks, threads\n\t\t// and semaphores can suspend the microthread, and no native lock may be held across that (lockcheck.cpp). The\n\t\t// new task, thread and semaphores are made first, put in place under the lock, and the old ones destroyed after.\n\t\t// What the window without the lock can meet: the process's death (Process::_notifyDead's kernel microthread\n\t\t// releases `_dtapeTask` and clears it, without this lock). The old task is held by a reference of our own across\n\t\t// the window, and the new objects go in only if the process is not dead and still has that task; otherwise its\n\t\t// death has the old task, and the new objects are given back.\n\t\tauto oldTask = _dtapeTask;\n\t\tconst auto newArchitecture = _architecture; // (the check-in's, set above under the lock)\n\t\tdtape_task_retain(oldTask);\n\t\tlock.unlock();\n\t\tauto newTask = dtape_task_create(oldTask, _nspid, this, static_cast<dserver_rpc_architecture_t>(newArchitecture));\n\t\tauto newThread = dtape_thread_create(newTask, mainThread->_nstid, mainThread.get());\n\t\tauto newForkWaitSemaphore = dtape_semaphore_create(newTask, 0);\n\t\tdtape_semaphore_t* newS2C[4] = { dtape_semaphore_create(newTask, 1), dtape_semaphore_create(newTask, 0),\n\t\t\tdtape_semaphore_create(newTask, 0), dtape_semaphore_create(newTask, 0) };\n\t\tlock.lock();\n\n\t\tif (_dead || _dtapeTask != oldTask) {\n\t\t\tlock.unlock();\n\t\t\tfor (auto semaphore : newS2C)\n\t\t\t\tdtape_semaphore_destroy(semaphore);\n\t\t\tdtape_semaphore_destroy(newForkWaitSemaphore);\n\t\t\tdtape_thread_release(newThread);\n\t\t\tdtape_task_release(newTask);\n\t\t\tdtape_task_release(oldTask); // (our own reference)\n\t\t\tlock.lock();\n\t\t} else {\n\t\t\t_dtapeTask = newTask;\n\t\t\tauto oldThread = std::exchange(mainThread->_dtapeThread, newThread);\n\n\t\t\t// the cancel flag's TSD slot belonged to the old image;\n\t\t\t// the new image registers its own when its libpthread initializes\n\t\t\tmainThread->_cancelMarkedAddress = 0;\n\n\t\t\t// the loader reports the new image's UUID once it has parsed the image\n\t\t\t_executableUuid = {};\n\n\t\t\tdtape_semaphore_t* oldS2C[4] = {\n\t\t\t\tstd::exchange(mainThread->_s2cPerformSempahore, newS2C[0]),\n\t\t\t\tstd::exchange(mainThread->_s2cReplySempahore, newS2C[1]),\n\t\t\t\tstd::exchange(mainThread->_s2cInterruptEnterSemaphore, newS2C[2]),\n\t\t\t\tstd::exchange(mainThread->_s2cInterruptExitSemaphore, newS2C[3]),\n\t\t\t};\n\t\t\tauto oldForkWaitSemaphore = std::exchange(_dtapeForkWaitSemaphore, newForkWaitSemaphore);\n\n\t\t\t// the old image's semaphores, thread and task, without the lock\n\t\t\tlock.unlock();\n\t\t\tfor (auto semaphore : oldS2C)\n\t\t\t\tdtape_semaphore_destroy(semaphore);\n\t\t\tdtape_semaphore_destroy(oldForkWaitSemaphore);\n\t\t\tdtape_thread_release(oldThread);\n\t\t\tdtape_task_release(oldTask); // (the process's reference)\n\t\t\tdtape_task_release(oldTask); // (our own)\n\t\t\tlock.lock();\n\t\t}\n"
OLD_FORK = "\t\t\t{\n\t\t\t\t// the parent may have died (or be dying) before we checked in;\n\t\t\t\t// its fork-wait semaphore is gone then and there's no one left to wake up\n\t\t\t\tstd::shared_lock parentLock(parent->_rwlock);\n\t\t\t\tif (parent->_dtapeForkWaitSemaphore) {\n\t\t\t\t\tdtape_semaphore_up(parent->_dtapeForkWaitSemaphore);\n\t\t\t\t}\n\t\t\t}\n"
NEW_FORK = "\t\t\t{\n\t\t\t\t// the parent may have died (or be dying) before we checked in;\n\t\t\t\t// its fork-wait semaphore is gone then and there's no one left to wake up\n\t\t\t\t// (juicebox: a reference taken under the parent's lock, the semaphore raised without it: lockcheck.cpp)\n\t\t\t\tdtape_semaphore_t* forkWaitSemaphore = nullptr;\n\t\t\t\t{\n\t\t\t\t\tstd::shared_lock parentLock(parent->_rwlock);\n\t\t\t\t\tforkWaitSemaphore = parent->_dtapeForkWaitSemaphore;\n\t\t\t\t\tif (forkWaitSemaphore)\n\t\t\t\t\t\tdtape_semaphore_retain(forkWaitSemaphore);\n\t\t\t\t}\n\t\t\t\tif (forkWaitSemaphore) {\n\t\t\t\t\tdtape_semaphore_up(forkWaitSemaphore);\n\t\t\t\t\tdtape_semaphore_release(forkWaitSemaphore);\n\t\t\t\t}\n\t\t\t}\n"
p = d + "/src/process.cpp"
s = open(p).read()
if "the emulation's part is done without this process's lock" not in s:
    assert s.count(OLD_EXEC) == 1, "process.cpp: notifyCheckin's exec branch is not as expected"
    s = s.replace(OLD_EXEC, NEW_EXEC, 1)
if "a reference taken under the parent's lock" not in s:
    assert s.count(OLD_FORK) == 1, "process.cpp: notifyCheckin's fork branch is not as expected"
    s = s.replace(OLD_FORK, NEW_FORK, 1)
if "#include <utility>" not in s:
    s = "#include <utility>\n" + s
open(p, "w").write(s)
p = d + "/src/thread.cpp"
s = open(p).read()
if "juicebox_current_microthread" not in s:
    old = "static thread_local std::shared_ptr<DarlingServer::Thread> currentThreadVar = nullptr;\n"
    assert s.count(old) == 1, "thread.cpp: currentThreadVar is not as expected"
    s = s.replace(old, old + """#if JUICEBOX_LOCKCHECK
// (juicebox-lockcheck.cpp: the rule, no native lock across a microthread suspend, and its check)
extern "C" void* juicebox_current_microthread(void) { return currentThreadVar.get(); }
extern "C" void juicebox_check_no_locks(void);
#endif
""", 1)
    old = """	if (interruptDisableCount > 0) {
		throw std::runtime_error("Attempt to suspend thread while interrupts disabled");
	}
"""
    assert s.count(old) == 1, "thread.cpp: Thread::suspend is not as expected"
    s = s.replace(old, old + """
	// No native lock (std::mutex, std::shared_mutex) may be held here: see juicebox-lockcheck.cpp.
#if JUICEBOX_LOCKCHECK
	juicebox_check_no_locks();
#endif
""", 1)
    open(p, "w").write(s)
for name, heads in (("locks.c", ["void dtape_mutex_lock(dtape_mutex_t* mutex) {\n"]),
                    ("semaphore.c", ["dtape_semaphore_wait_result_t dtape_semaphore_down(dtape_semaphore_t* semaphore) {\n",
                                     "bool dtape_semaphore_down_simple(dtape_semaphore_t* semaphore) {\n"]),
                    ("condvar.c", ["void dtape_condvar_wait(dtape_condvar_t* condvar, dtape_mutex_t* mutex) {\n"])):
    p = d + "/duct-tape/src/" + name
    s = open(p).read()
    if "juicebox_check_no_locks" in s:
        continue
    for head in heads:
        assert s.count(head) == 1, (name, head)
        s = s.replace(head, head + "#if JUICEBOX_LOCKCHECK\n\tjuicebox_check_no_locks(); // (a call that can suspend the microthread)\n#endif\n", 1)
    s = "#if JUICEBOX_LOCKCHECK\nvoid juicebox_check_no_locks(void);\n#endif\n" + s
    open(p, "w").write(s)
p = d + "/CMakeLists.txt"
s = open(p).read()
if "JUICEBOX_LOCKCHECK" not in s:
    old = "option(DSERVER_SINGLE_THREADED \"Only use a single thread per workqueue in darlingserver\" ON)\n"
    assert s.count(old) == 1, "darlingserver's CMakeLists.txt: DSERVER_SINGLE_THREADED is not as expected"
    s = s.replace(old, old + """
# (juicebox) the check of the rule "no native lock across a microthread suspend" (src/juicebox-lockcheck.cpp)
option(JUICEBOX_LOCKCHECK "Log where a microthread can suspend while holding a native lock" OFF)
if (JUICEBOX_LOCKCHECK)
	add_compile_definitions(JUICEBOX_LOCKCHECK=1)
else()
	add_compile_definitions(JUICEBOX_LOCKCHECK=0)
endif()
""", 1)
    s += """
if (JUICEBOX_LOCKCHECK)
	target_sources(darlingserver PRIVATE src/juicebox-lockcheck.cpp)
	target_link_options(darlingserver PRIVATE -Wl,--wrap=pthread_mutex_lock -Wl,--wrap=pthread_mutex_trylock
		-Wl,--wrap=pthread_mutex_unlock -Wl,--wrap=pthread_rwlock_rdlock -Wl,--wrap=pthread_rwlock_wrlock
		-Wl,--wrap=pthread_rwlock_tryrdlock -Wl,--wrap=pthread_rwlock_trywrlock -Wl,--wrap=pthread_rwlock_unlock)
endif()
"""
    open(p, "w").write(s)
PY
# darlingserver under ThreadSanitizer, for the multi-worker server: a debug build, compiled out unless asked for
# (cmake -DJUICEBOX_TSAN=ON -DDSERVER_SINGLE_THREADED=OFF in the build directory, then ninja darlingserver; it needs
# apt's libclang-rt-18-dev). darlingserver/tsan.py says what it changes; docs/per-processor-server.md, B (iii), what it
# found, and which of its reports are known to be benign.
python3 "$HERE/darlingserver/tsan.py" "$D/src/external/darlingserver" > /dev/null
# darling (the launcher): a prefix over another root (DARLING_LOWER_PATH) starts empty. Darling's own skeleton (a real
# /var, its passwd and group files) would lie over Apple's files: /var is a link to private/var there.
grep -q "a prefix over another root" "$D/src/startup/darling.c" || python3 - "$D/src/startup/darling.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = """		// Inspect the user-controlled tree with the invoking user's credentials.
		useInvokingIds();
		enum darling_prefix_state state = darlingClassifyPrefix(prefix);"""
assert old in s
s = s.replace(old, """		// a prefix over another root: whatever is there is its writable layer
		if (getenv("DARLING_LOWER_PATH") != NULL)
			return 1;
""" + old, 1)
old = "	fprintf(stderr, \"Setting up a new Darling prefix at %s\\n\", prefix);"
assert old in s
s = s.replace(old, """	if (getenv("DARLING_LOWER_PATH") != NULL)
	{
		createDir(prefix);
		return;
	}
""" + old, 1)
open(p, "w").write(s)
PY
# darlingserver: which Linux thread a new thread is, asked of Linux. A thread's first message names it by its ID in the
# container's PID namespace; darlingserver, which lives outside it, looked for the thread by reading
# /proc/<pid>/task and each unregistered thread's status file for a matching NSpid. A listing of that directory is
# not a snapshot: Linux keeps its place in it by counting, so a thread that ends while it is read makes it skip one
# that is there. With threads ending and starting at once (tools/threads/churn.c) the new thread was the one skipped,
# about one run in eight; the other way of finding it wants a single unknown thread or a stack hint, and its first
# message (thread_self_trap, from applehost's adoption of the thread, before mldr's check-in) has neither. The
# message was then dropped "from non-existent thread", "the caller gets no reply": the new thread waited for ever for
# an answer and the thread that made it spun in __darling_thread_create (powerd, on one boot; churn, now and then).
# Linux translates the ID itself (NS_GET_PID_FROM_PIDNS on the process's PID namespace, Linux 6.11): one call, no
# listing, and less to do for every thread made. The listing stays for kernels without it, and is read again a few
# times when it does not have the thread.
grep -q NS_GET_PID_FROM_PIDNS "$D/src/external/darlingserver/src/thread.cpp" || python3 - "$D/src/external/darlingserver/src/thread.cpp" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = """	_tid = -1;

	auto& scanRegistry = threadRegistry();
	for (const auto& entry: std::filesystem::directory_iterator("/proc/" + std::to_string(process->id()) + "/task")) {"""
assert s.count(old) == 1
s = s.replace(old, """	_tid = -1;

	{
		// NS_GET_PID_FROM_PIDNS: the ID, in this process's namespace, of the thread that has `nsid` in the namespace
		// the descriptor names. Taken only for a thread of this very process.
		const std::string base = "/proc/" + std::to_string(process->id());
		int pidNamespace = open((base + "/ns/pid").c_str(), O_RDONLY | O_CLOEXEC);
		if (pidNamespace >= 0) {
			int here = ioctl(pidNamespace, _IOR(0xb7, 0x6, int), (int) nsid);
			close(pidNamespace);
			if (here > 0 && access((base + "/task/" + std::to_string(here)).c_str(), F_OK) == 0) {
				_tid = here;
			}
		}
	}

	auto& scanRegistry = threadRegistry();
	for (int attempt = 0; _tid == -1 && attempt < 4; ++attempt)
	for (const auto& entry: std::filesystem::directory_iterator("/proc/" + std::to_string(process->id()) + "/task")) {""", 1)
for header in ("#include <sys/ioctl.h>", "#include <fcntl.h>", "#include <unistd.h>"):
    if header not in s:
        s = header + "\n" + s
open(p, "w").write(s)
PY
# darlingserver: a call it cannot place is answered, not dropped. When the process or the thread a message names
# cannot be found, callFromMessage logged "from non-existent thread ... dropped, the caller gets no reply" and went
# on; a caller that was there waited in recvmsg for ever (a new thread's first call, before the lookup was made
# sure: powerd on one boot, tools/threads/churn.c one run in eight). What is still seen of it is a thread that sent
# a call as its process ended (the process a zombie by the time the message is read): nobody waits there. Either way
# the sender is now sent the call's number and ESRCH, which the client's stub takes for a failed call (it reads the
# short answer, says "BAD RECEIVE MESSAGE" and returns an error) instead of waiting; to a sender that is gone the
# answer goes nowhere.
grep -q "answered ESRCH" "$D/src/external/darlingserver/src/call.cpp" || python3 - "$D/src/external/darlingserver/src/call.cpp" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = """			// ignore this call
			// TODO: instead of ignoring it, we should return a generic reply indicating `-ESRCH` or something like that.
			return nullptr;"""
assert s.count(old) == 2
s = s.replace(old, """			// answered ESRCH: the call's number and the error, which a caller that is still there takes for a failed
			// call instead of waiting for ever
			{
				Message refusal(sizeof(dserver_rpc_replyhdr_t), 0);
				refusal.setAddress(requestMessage.address());
				auto refused = reinterpret_cast<dserver_rpc_replyhdr_t*>(refusal.data().data());
				refused->number = header->number;
				refused->code = -ESRCH;
				Server::sharedInstance().sendMessage(std::move(refusal));
			}
			return nullptr;""")
s = s.replace("; dropped, the caller gets no reply", "; answered ESRCH")
open(p, "w").write(s)
PY
# darlingserver: a new prefix over another root (DARLING_LOWER_PATH) is not given a copy of every directory of
# Darling's own tree. Those directories lay in the writable layer over whatever Apple's root has at the same path,
# and where that is a link (/System/Library/PrivateFrameworks/MobileDevice.framework and two more are links into
# /Library/Apple) an empty directory took its place: "dyld: Library not loaded: .../MobileDevice.framework/
# Versions/A/MobileDevice" for whatever links to it (Xcode's CoreDevice, and so actool).
grep -q "another root has its own directories" "$D/src/external/darlingserver/src/darlingserver.cpp" || python3 - "$D/src/external/darlingserver/src/darlingserver.cpp" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = """static bool mirrorDirectoriesIntoPrefix(int prefixFd, uid_t uid, gid_t gid) {
"""
assert old in s
s = s.replace(old, old + """	// (another root has its own directories: nothing of Darling's tree is mirrored over them)
	if (getenv("DARLING_LOWER_PATH") != NULL)
		return true;
""", 1)
open(p, "w").write(s)
PY
# darlingserver: a thread's semaphore for calls the server makes into its program is gone (and its pointer null)
# while the program execs and once the thread has ended; a call into the program that finishes just then gave the
# null pointer to the semaphore's "up" and the server stopped, and with it every program of the container, a few
# seconds into some boots and more often under load (a build's many short processes).
sed -i 's/^\(\t*\)dtape_semaphore_up(_s2cPerformSempahore);/\1if (_s2cPerformSempahore) dtape_semaphore_up(_s2cPerformSempahore);/; s/if (!dtape_semaphore_down_simple(_s2cPerformSempahore)) {/if (!_s2cPerformSempahore || !dtape_semaphore_down_simple(_s2cPerformSempahore)) {/' "$D/src/external/darlingserver/src/thread.cpp"
# darlingserver: memory that is a shared mapping of iokitd's memory for an IOSurface or a GPU resource (a shared
# memory file of its making, "iokitd-...", or a memfd) is shared as that file when a memory entry is made of it.
# It was taken for a file's mapping and given out as a snapshot: the simulator's processes get every IOSurface as a
# memory entry from the Mac's side, so a surface the GPU drew into stayed as it was when it was handed over, zeros.
# The simulator's icon service draws each icon into one, found "a fully transparent image" and showed its
# placeholder grid.
# Each edit is made where it is missing, file by file: the block once skipped as a whole when memory.c had its part,
# so a process.cpp put back by itself (git checkout) lost its lines for good, built without a word, and the icons
# drew blank again.
python3 - "$D/src/external/darlingserver" <<'PY'
import sys
d = sys.argv[1]
def edit(path, old, new, count=1):
    s = open(d + path).read()
    if s.count(new) == count:
        return
    assert s.count(old) == count, (path, old, s.count(old))
    open(d + path, "w").write(s.replace(old, new))
edit("/duct-tape/include/darlingserver/duct-tape/types.h", "	bool anon_shared; // x86Sim: MAP_SHARED|MAP_ANON memory (not a file)\n",
     "	bool anon_shared; // x86Sim: MAP_SHARED|MAP_ANON memory (not a file)\n	bool memfd_shared; // a shared mapping of a memfd\n	uint32_t linux_pid; // the process, as /proc names it\n")
edit("/internal-include/darlingserver/process.hpp", '			bool anonShared; // x86Sim: MAP_SHARED|MAP_ANON (shmem, "/dev/zero (deleted)" in maps)\n',
     '			bool anonShared; // x86Sim: MAP_SHARED|MAP_ANON (shmem, "/dev/zero (deleted)" in maps)\n			bool memfdShared = false; // a shared mapping of a memfd, or of shared memory of iokitd\n')
edit("/src/process.cpp", '				info.anonShared = info.shared && q.vma_name_size > 0 && strncmp(name, "/dev/zero", 9) == 0;\n',
     '				info.anonShared = info.shared && q.vma_name_size > 0 && strncmp(name, "/dev/zero", 9) == 0;\n				info.memfdShared = info.shared && q.vma_name_size > 0 && (strncmp(name, "/memfd:", 7) == 0 || strstr(name, "/iokitd-") != nullptr);\n')
edit("/src/process.cpp", '				info.anonShared = info.shared && pathView.rfind("/dev/zero", 0) == 0;\n',
     '				info.anonShared = info.shared && pathView.rfind("/dev/zero", 0) == 0;\n				info.memfdShared = info.shared && (pathView.rfind("/memfd:", 0) == 0 || pathView.find("/iokitd-") != std::string_view::npos);\n')
edit("/src/server.cpp", "			memory_region_info->anon_shared = info.anonShared; // x86Sim\n",
     "			memory_region_info->anon_shared = info.anonShared; // x86Sim\n			memory_region_info->memfd_shared = info.memfdShared;\n			memory_region_info->linux_pid = (uint32_t) static_cast<DarlingServer::Process*>(task_context)->id();\n")
edit("/duct-tape/src/memory.c", "int fstat(int fd, void* buf); // x86Sim: x86_64 struct stat, only st_ino is read\n",
     "int fstat(int fd, void* buf); // x86Sim: x86_64 struct stat, only st_ino is read\nint open(const char* path, int flags, ...);\n")
edit("/duct-tape/src/memory.c", """	if (region_info.shared && count != 0) {
		// x86Sim: a MAP_SHARED mapping that is none of our memfds (a file mapping): any entry here is""",
"""	if (region_info.shared && region_info.memfd_shared && region_end >= start + size) {
		// a memfd that is not one of ours (see install.sh): shared as that file, found through the process's mapping
		char path[64];
		snprintf(path, sizeof(path), "/proc/%u/map_files/%lx-%lx", region_info.linux_pid, (unsigned long) region_info.start_address, (unsigned long) region_end);
		int fd = open(path, 02 /* O_RDWR */ | 02000000 /* O_CLOEXEC */);
		uint64_t st[18];
		dtape_map_shared_descriptor_t* made = NULL;
		if (fd >= 0 && fstat(fd, st) == 0) {
			made = dtape_map_shared_descriptor_create(fd, st[6] /* st_size */);
		}
		if (made) {
			uint64_t byte_offset = region_info.map_offset + (start - region_info.start_address);
			dtape_map_shared_entry_t* entry;
			dtape_map_shared_entry_t* tmp;
			DTAPE_FOREACH_OVERLAP_SAFE(entry, tmp, map, start, size) {
				if (entry->address + entry->size <= start || entry->address >= start + size) {
					continue;
				}
				RB_REMOVE(dtape_map_shared_entry_head, &map->shared_entries, entry);
				dtape_map_shared_entry_destroy(entry);
			}
			entry = dtape_map_shared_entry_create(start, size, byte_offset >> map->dtape_page_shift, made);
			if (entry) {
				dtape_map_insert_shared_entry_locked(map, entry);
			}
			dtape_mutex_unlock(&map->shared_entry_lock);
			*out_descriptor = made;
			*out_byte_offset = byte_offset;
			return KERN_SUCCESS;
		}
		if (fd >= 0) {
			close(fd);
		}
	}
	if (region_info.shared && count != 0) {
		// x86Sim: a MAP_SHARED mapping that is none of our memfds (a file mapping): any entry here is""")
PY
# darlingserver: a task's audit token is read whole, never torn. It changes while the task runs (task_set_info's audit
# session and user, flavor 'AUDT', from launchd; a uid or gid change), and was copied without the task lock by
# task_info(TASK_AUDIT_TOKEN), each message's trailer (ipc_kmsg, mach_msg, ipc_mig) and the shared message queue's
# token history: with more than one worker (docs/per-processor-server.md, B (iii)), such a copy could take half of the
# old token and half of the new. The writers (under the task lock already) mark a change with a sequence number, and
# readers copy it as a sequence lock's data. Each file is edited where its part is missing.
python3 - "$D/src/external/darlingserver/duct-tape" <<'PY'
import sys
d = sys.argv[1]

def edit(path, check, pairs):
    p = d + path
    s = open(p).read()
    if check in s:
        return
    for old, new in pairs:
        assert s.count(old) == 1, (path, old)
        s = s.replace(old, new, 1)
    open(p, "w").write(s)

edit("/internal-include/darlingserver/duct-tape/task.h", "audit_token_seq", [
    ("	struct dtape_sq_region* sq_region;\n	struct task xnu_task;\n",
     "	struct dtape_sq_region* sq_region;\n	// odd while the audit token changes (see dtape_task_audit_token())\n	uint32_t audit_token_seq;\n	struct task xnu_task;\n"),
    ("void dtape_task_init(void);\n",
     """// The task's audit token, whole. It can change while another worker reads it, so it's read as a sequence lock's data:
// writers hold the task lock and bracket a change with dtape_task_audit_token_change_begin()/_end().
static inline audit_token_t dtape_task_audit_token(task_t xnu_task) {
	dtape_task_t* task = dtape_task_for_xnu_task(xnu_task);
	audit_token_t token;
	uint32_t before, after;
	do {
		before = __atomic_load_n(&task->audit_token_seq, __ATOMIC_ACQUIRE);
		for (int i = 0; i < 8; ++i) {
			token.val[i] = __atomic_load_n(&xnu_task->audit_token.val[i], __ATOMIC_RELAXED);
		}
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		after = __atomic_load_n(&task->audit_token_seq, __ATOMIC_RELAXED);
	} while ((before & 1) || before != after);
	return token;
};

static inline void dtape_task_audit_token_change_begin(task_t xnu_task) {
	dtape_task_t* task = dtape_task_for_xnu_task(xnu_task);
	__atomic_store_n(&task->audit_token_seq, task->audit_token_seq + 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
};

static inline void dtape_task_audit_token_set(task_t xnu_task, int index, unsigned int value) {
	__atomic_store_n(&xnu_task->audit_token.val[index], value, __ATOMIC_RELAXED);
};

static inline void dtape_task_audit_token_change_end(task_t xnu_task) {
	dtape_task_t* task = dtape_task_for_xnu_task(xnu_task);
	__atomic_store_n(&task->audit_token_seq, task->audit_token_seq + 1, __ATOMIC_RELEASE);
};

void dtape_task_init(void);
"""),
])
edit("/src/task.c", "dtape_task_audit_token(", [
    ("	task->sq_region = NULL;\n", "	task->sq_region = NULL;\n	task->audit_token_seq = 0;\n"),
    ("		task->xnu_task.audit_token = parent_task->xnu_task.audit_token;\n",
     "		task->xnu_task.audit_token = dtape_task_audit_token(&parent_task->xnu_task);\n"),
    ("""	if (new_uid != -1) {
		task->xnu_task.audit_token.val[1] = new_uid;
	}
	if (new_gid != -1) {
		task->xnu_task.audit_token.val[2] = new_gid;
	}
""", """	dtape_task_audit_token_change_begin(&task->xnu_task);
	if (new_uid != -1) {
		dtape_task_audit_token_set(&task->xnu_task, 1, new_uid);
	}
	if (new_gid != -1) {
		dtape_task_audit_token_set(&task->xnu_task, 2, new_gid);
	}
	dtape_task_audit_token_change_end(&task->xnu_task);
"""),
    ("			*audit_token_p = task->xnu_task.audit_token;\n",
     "			*audit_token_p = dtape_task_audit_token(&task->xnu_task);\n"),
    ("""		task->audit_token.val[6] = (unsigned int) task_info_in[0];
		task->audit_token.val[0] = (unsigned int) task_info_in[1];
""", """		dtape_task_audit_token_change_begin(task);
		dtape_task_audit_token_set(task, 6, (unsigned int) task_info_in[0]);
		dtape_task_audit_token_set(task, 0, (unsigned int) task_info_in[1]);
		dtape_task_audit_token_change_end(task);
"""),
])
edit("/xnu/osfmk/ipc/ipc_kmsg.c", "dtape_task_audit_token(", [
    ("	trailer->msgh_audit = current_thread()->task->audit_token;\n",
     "	trailer->msgh_audit = dtape_task_audit_token(current_thread()->task);\n"),
])
edit("/src/mach_sq.c", "dtape_task_audit_token(", [
    ("""	e->audit_token = task->audit_token;
	dsq_tokens_push(&region->view, (const uint32_t*) &task->sec_token, (const uint32_t*) &task->audit_token);
""", """	e->audit_token = dtape_task_audit_token(task);
	dsq_tokens_push(&region->view, (const uint32_t*) &task->sec_token, (const uint32_t*) &e->audit_token);
"""),
])
edit("/xnu/osfmk/ipc/mach_msg.c", "dtape_task_audit_token(", [
    ("	trailer->msgh_audit = current_thread()->task->audit_token;\n",
     "	trailer->msgh_audit = dtape_task_audit_token(current_thread()->task);\n"),
])
edit("/xnu/osfmk/kern/ipc_mig.c", "dtape_task_audit_token(", [
    ("#include <libkern/OSAtomic.h>\n", "#include <libkern/OSAtomic.h>\n#include <darlingserver/duct-tape/task.h>\n"),
    ("		max_trailer->msgh_audit = current_thread()->task->audit_token;\n",
     "		max_trailer->msgh_audit = dtape_task_audit_token(current_thread()->task);\n"),
])
print("audit token: in place")
PY
# darlingserver: psynch's hash mask is written once. Every process's table is made with the same size, and each made
# wrote the shared mask (pthhash) again, while another worker read it (a process's table deleted, a lookup):
# docs/per-processor-server.md, B (iii). It's set by the first process's table now, before anything can read it for one.
grep -q "the mask is set once" "$D/src/external/darlingserver/duct-tape/pthread/kern_synch.c" || python3 - "$D/src/external/darlingserver/duct-tape/pthread/kern_synch.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = """	void *ptr = hashinit(PTH_HASHSIZE, M_PCB, &pthhash);
	if (ptr == NULL) {
		panic("pth_proc_hashinit: hash init returned 0\\n");
	}
"""
assert s.count(old) == 1, "kern_synch.c: _pth_proc_hashinit is not as expected"
s = s.replace(old, """	u_long mask;
	void *ptr = hashinit(PTH_HASHSIZE, M_PCB, &mask);
	if (ptr == NULL) {
		panic("pth_proc_hashinit: hash init returned 0\\n");
	}
	// (juicebox) every process's table has this size, so the mask is set once, by the first: written by each, it was
	// written while another worker read it
	if (pthhash != mask) {
		pthhash = mask;
	}
""", 1)
open(p, "w").write(s)
PY
# darlingserver: the real user and group IDs a process keeps while they differ from the effective ones (seteuid(), a
# set-user-ID exec) are the server's, per task, so that a fork and an exec keep them as on a Mac (sudo, run by a user,
# is root by its effective ID and knows its caller by the real one). They were the process's own memory, which an exec
# replaces (patch-kernel.py). A new call, real_ids, last in the list, so no call's number moves: `set` 0 reads them,
# 1 sets both; -1 is "none kept". Each file is edited where its part is missing.
python3 - "$D/src/external/darlingserver" <<'PY'
import sys
d = sys.argv[1]

def edit(path, check, pairs):
    p = d + path
    s = open(p).read()
    if check in s:
        return
    for old, new in pairs:
        assert s.count(old) == 1, (path, old, s.count(old))
        s = s.replace(old, new, 1)
    open(p, "w").write(s)

edit("/scripts/generate-rpc-wrappers.py", "'real_ids'", [
    ("""	], [], XNU_TRAP_CALL | XNU_TRAP_NOPREFIX | XNU_TRAP_NOSUFFIX | XNU_TRAP_NO_DTAPE_DEF | ALLOW_INTERRUPTIONS),
]

ALLOWED_PRIVATE_TYPES = [""", """	], [], XNU_TRAP_CALL | XNU_TRAP_NOPREFIX | XNU_TRAP_NOSUFFIX | XNU_TRAP_NO_DTAPE_DEF | ALLOW_INTERRUPTIONS),

	# (juicebox) the real user and group IDs kept while they differ from the effective ones; -1 is none kept.
	# `set` 0 only reads them; 1 sets both
	('real_ids', [
		('set', 'int32_t'),
		('real_uid', 'int32_t'),
		('real_gid', 'int32_t'),
	], [
		('kept_uid', 'int32_t'),
		('kept_gid', 'int32_t'),
	]),
]

ALLOWED_PRIVATE_TYPES = ["""),
])
edit("/duct-tape/internal-include/darlingserver/duct-tape/task.h", "kept_real_uid", [
    ("	uint32_t audit_token_seq;\n",
     "	uint32_t audit_token_seq;\n	// the real IDs kept while they differ from the effective ones (-1: none), under the task lock\n	int32_t kept_real_uid;\n	int32_t kept_real_gid;\n"),
])
edit("/duct-tape/src/task.c", "dtape_task_real_ids", [
    ("	task->audit_token_seq = 0;\n",
     "	task->audit_token_seq = 0;\n	task->kept_real_uid = parent_task ? parent_task->kept_real_uid : -1;\n	task->kept_real_gid = parent_task ? parent_task->kept_real_gid : -1;\n"),
    ("void dtape_task_uidgid(dtape_task_t* task, int new_uid, int new_gid, int* old_uid, int* old_gid) {\n",
     """void dtape_task_real_ids(dtape_task_t* task, int set, int real_uid, int real_gid, int* kept_uid, int* kept_gid) {
	task_lock(&task->xnu_task);
	if (set) {
		task->kept_real_uid = real_uid;
		task->kept_real_gid = real_gid;
	}
	if (kept_uid) {
		*kept_uid = task->kept_real_uid;
	}
	if (kept_gid) {
		*kept_gid = task->kept_real_gid;
	}
	task_unlock(&task->xnu_task);
};

void dtape_task_uidgid(dtape_task_t* task, int new_uid, int new_gid, int* old_uid, int* old_gid) {
"""),
])
edit("/duct-tape/include/darlingserver/duct-tape.h", "dtape_task_real_ids", [
    ("void dtape_task_uidgid(dtape_task_t* task, int new_uid, int new_gid, int* old_uid, int* old_gid);\n",
     "void dtape_task_uidgid(dtape_task_t* task, int new_uid, int new_gid, int* old_uid, int* old_gid);\nvoid dtape_task_real_ids(dtape_task_t* task, int set, int real_uid, int real_gid, int* kept_uid, int* kept_gid);\n"),
])
edit("/src/call.cpp", "RealIds::processCall", [
    ("void DarlingServer::Call::Uidgid::processCall() {\n",
     """void DarlingServer::Call::RealIds::processCall() {
	int code = 0;
	int uid = -1;
	int gid = -1;

	if (auto thread = _thread.lock()) {
		if (auto process = thread->process()) {
			dtape_task_real_ids(process->_dtapeTask, _body.set, _body.real_uid, _body.real_gid, &uid, &gid);
		} else {
			code = -ESRCH;
		}
	} else {
		code = -ESRCH;
	}

	_sendReply(code, uid, gid);
};

void DarlingServer::Call::Uidgid::processCall() {
"""),
])
PY
# darlingserver's XNU: mach_ports_register takes a port whose receive right is immovable, as today's XNU does
# (launchd makes its bootstrap port so, then registers it; the older check refused it and launchd aborted)
sed -i 's/if (IP_VALID(ports\[i\]) \&\& (ports\[i\]->ip_immovable_receive || ports\[i\]->ip_immovable_send)) {/if (IP_VALID(ports[i]) \&\& ports[i]->ip_immovable_send) {/' "$D/src/external/darlingserver/duct-tape/xnu/osfmk/kern/ipc_tt.c"
# ... and so does task_set_special_port (xpcproxy gives a service of a per-user domain its bootstrap port, whose
# receive right launchd made immovable; refused, xpcproxy stops with: assertion failure: "kr" -> 17)
python3 - "$D/src/external/darlingserver/duct-tape/xnu/osfmk/kern/ipc_tt.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
at = s.index("\ntask_set_special_port(\n")
old = "	if (IP_VALID(port) && (port->ip_immovable_receive || port->ip_immovable_send)) {"
if old in s[at:at + 600]:
    s = s[:at] + s[at:].replace(old, "	if (IP_VALID(port) && port->ip_immovable_send) {", 1)
    open(p, "w").write(s)
PY
# ... and a task's audit session: task_set_info with a flavor of applehost's own ('AUDT') puts the session's ID and its audit user in the
# task's audit token, which every message the task sends carries and its children start with. (XNU keeps the
# session with the process's credentials; the emulation has none, and applehost keeps them: applehost.c.)
python3 - "$D/src/external/darlingserver/duct-tape/src/task.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = """	if (task == TASK_NULL) {
		return KERN_INVALID_ARGUMENT;
	}
	return flavor == TASK_TRACE_MEMORY_INFO ? KERN_NOT_SUPPORTED : KERN_INVALID_ARGUMENT;
"""
new = """	if (task == TASK_NULL) {
		return KERN_INVALID_ARGUMENT;
	}
	if (flavor == 0x41554454 && task_info_count >= 2) {
		// agent-sim (macos): the task's audit session and audit user
		task_lock(task);
		task->audit_token.val[6] = (unsigned int) task_info_in[0];
		task->audit_token.val[0] = (unsigned int) task_info_in[1];
		task_unlock(task);
		dtape_sq_task_tokens_changed(dtape_task_for_xnu_task(task));
		return KERN_SUCCESS;
	}
	return flavor == TASK_TRACE_MEMORY_INFO ? KERN_NOT_SUPPORTED : KERN_INVALID_ARGUMENT;
"""
if "task_info_in[1];" not in s:
    if "0x41554454" in s:
        # (an earlier form of this edit, which took the session alone)
        a = s.index("	if (flavor == 0x41554454")
        s = s[:a] + s[s.index("	return flavor == TASK_TRACE_MEMORY_INFO", a):]
    assert s.count(old) == 1
    open(p, "w").write(s.replace(old, new))
PY
# mldr: a program for macOS (an arm64e or arm64 slice, in a root with a baked cache) is started as applehost, which
# serves it. Its DYLD_ variables are hidden from Darling's dyld, which loads applehost from Darling's own tree.
python3 - "$D/src/startup/mldr/mldr.c" <<'PY'
import re, sys
p = sys.argv[1]
s = open(p).read()
m = re.search(r"static void host_apple_program\(struct load_results\* lr\)\n\{.*?\n\}\n", s, re.S)
if m and "nenv" in m.group(0):
    s = s[:m.start()] + """static void host_apple_program(struct load_results* lr)
{
	for (size_t i = 0; i < lr->envc; i++)
		if (strncmp(lr->envp[i], "DYLD_", 5) == 0)
			lr->envp[i][0] = 'd';
}
""" + s[m.end():]
    open(p, "w").write(s)
PY
grep -q apple_userland_program "$D/src/startup/mldr/mldr.c" || python3 - "$D/src/startup/mldr/mldr.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = "int main(int argc, char** argv, char** envp)\n{"
assert old in s
s = s.replace(old, r"""#if defined(__aarch64__)
// applehost (agent-sim's macos/): is this a program of Apple's macOS, in a root whose dyld cache is baked?
static bool apple_userland_program(const char* path)
{
	uint8_t head[8 + 20 * 8];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	ssize_t n = read(fd, head, sizeof(head));
	close(fd);
	if (n < 32)
		return false;
	bool arm64e = false;
	uint32_t magic = ((uint32_t)head[0] << 24) | (head[1] << 16) | (head[2] << 8) | head[3];
	if (magic == 0xcafebabe)
	{
		uint32_t count = ((uint32_t)head[4] << 24) | (head[5] << 16) | (head[6] << 8) | head[7];
		for (uint32_t i = 0; i < count && 8 + (i + 1) * 20 <= (uint32_t)n; i++)
		{
			const uint8_t* a = head + 8 + i * 20;
			uint32_t type = ((uint32_t)a[0] << 24) | (a[1] << 16) | (a[2] << 8) | a[3];
			uint32_t subtype = ((uint32_t)a[4] << 24) | (a[5] << 16) | (a[6] << 8) | a[7];
			if (type == 0x0100000c) // (any arm64 slice: see below)
				arm64e = true;
		}
	}
	else if (magic == 0xcffaedfe)
	{
		uint32_t type, subtype, filetype;
		memcpy(&type, head + 4, 4);
		memcpy(&subtype, head + 8, 4);
		memcpy(&filetype, head + 12, 4);
		// (arm64e, the system's own, or plain arm64, what everybody else's programs are: a Mac runs both on the
		// arm64e cache, with Apple's dyld)
		arm64e = type == 0x0100000c && filetype == 2 /* MH_EXECUTE */;
	}
	if (!arm64e)
		return false;
	// the root: the directory above the program that holds a baked cache
	static char dir[4096], marker[4200];
	strncpy(dir, path, sizeof(dir) - 1);
	for (;;)
	{
		char* slash = strrchr(dir, '/');
		if (slash == NULL || slash == dir)
			return false;
		*slash = '\0';
		snprintf(marker, sizeof(marker), "%s/System/Library/dyld/baked/map.txt", dir);
		if (access(marker, R_OK) == 0)
			return true;
	}
}

// Its DYLD_ variables are for Apple's dyld, not for Darling's (which loads applehost): out of Darling's dyld's sight,
// in place (the strings' lengths and places stay: the stack is built from them as they lie). applehost puts them back.
static void host_apple_program(struct load_results* lr)
{
	for (size_t i = 0; i < lr->envc; i++)
		if (strncmp(lr->envp[i], "DYLD_", 5) == 0)
			lr->envp[i][0] = 'd';
}
#endif

""" + old, 1)
old = """#ifdef __i386__
	load(filename, CPU_TYPE_X86, false, argv, &mldr_load_results); // accept i386 only
#else
	load(filename, 0, false, argv, &mldr_load_results);
#endif"""
assert old in s
s = s.replace(old, """#ifdef __i386__
	load(filename, CPU_TYPE_X86, false, argv, &mldr_load_results); // accept i386 only
#elif defined(__aarch64__)
	if (apple_userland_program(filename))
	{
		// filename stays the program's (executable_path, which applehost reads); applehost is what is loaded
		host_apple_program(&mldr_load_results);
		load(INSTALL_PREFIX "/libexec/darling/usr/libexec/darling/applehost", 0, false, argv, &mldr_load_results);
	}
	else
		load(filename, 0, false, argv, &mldr_load_results);
#else
	load(filename, 0, false, argv, &mldr_load_results);
#endif""", 1)
open(p, "w").write(s)
PY
# (a checkout whose mldr.c was patched before plain arm64 programs were taken too: the same change, in place)
python3 - "$D/src/startup/mldr/mldr.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
a = "			if (type == 0x0100000c && (subtype & 0xffffff) == 2)\n				arm64e = true;"
b = "		arm64e = type == 0x0100000c && (subtype & 0xffffff) == 2 && filetype == 2 /* MH_EXECUTE */;"
if a in s or b in s:
    s = s.replace(a, "			if (type == 0x0100000c)\n				arm64e = true;")
    s = s.replace(b, "		arm64e = type == 0x0100000c && filetype == 2 /* MH_EXECUTE */;")
    open(p, "w").write(s)
PY
# mldr: of a universal file's arm64 slices, arm64e before the ones it does not know (macOS 27's files carry a third
# slice, subtype 12, after arm64e; "the last one" took it)
grep -q mldr_subtype_rank "$D/src/startup/mldr/fat_slice.c" || python3 - "$D/src/startup/mldr/fat_slice.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = """		if (native != 0 && s.cputype == native)
		{
			native_best = s;
			have_native = 1;
		}"""
assert old in s
s = s.replace(old, """		if (native != 0 && s.cputype == native)
		{
			if (!have_native || mldr_subtype_rank(s.cpusubtype) >= mldr_subtype_rank(native_best.cpusubtype))
				native_best = s;
			have_native = 1;
		}""", 1)
s = s.replace("enum mldr_fat_result mldr_fat_select(", """// arm64e (2) first, then the plain subtypes (0, 1), then any other
static int mldr_subtype_rank(uint32_t subtype)
{
	subtype &= 0xffffff;
	return subtype == 2 ? 3 : subtype <= 1 ? 2 : 1;
}

enum mldr_fat_result mldr_fat_select(""", 1)
open(p, 'w').write(s)
PY
# mldr: Darling's dyld from Darling's own tree, whatever the root holds at /usr/lib/dyld (Apple's, in an Apple root:
# run natively it would make XNU's system calls to Linux)
grep -q "Darling's dyld, from Darling's own tree" "$D/src/startup/mldr/loader.c" || python3 - "$D/src/startup/mldr/loader.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = "				load(path, header.cputype, true, NULL, lr);"
assert s.count(old) == 1
s = s.replace(old, """				// Darling's dyld, from Darling's own tree: the root's /usr/lib/dyld may be Apple's (applehost maps that one)
				path = (char*) INSTALL_PREFIX "/libexec/darling/usr/lib/dyld";
				load(path, CPU_TYPE_ARM64 == header.cputype ? header.cputype : header.cputype, true, NULL, lr);""")
open(p, 'w').write(s)
PY
# mldr: a program of Darling's own, started inside a root of Apple's (by one of Apple's programs, whose system call
# filter it inherits: any svc from below 2^46 is taken for Apple's code) is loaded above 2^46, where Darling's dyld
# then puts its libraries too. Such a program is started with DYLD_ROOT_PATH naming Darling's tree
# (/Volumes/SystemRoot/usr/local/libexec/darling): its libraries are not the root's.
python3 - "$D/src/startup/mldr" <<'PY'
import sys
d = sys.argv[1]
p = d + "/loader.c"
s = open(p).read()
if "mldr_load_high" not in s:
    old = """		if (base == 0) {
			mmap_hint = (void*)next_low_addr;
			managed_slot = 1;
		}
"""
    assert old in s
    s = s.replace(old, old + """		extern int mldr_load_high;
		if (mldr_load_high && header.filetype == MH_EXECUTE) {
			mmap_hint = (void*)0x460000000000ULL;
			managed_slot = 1;
		}
""", 1)
    open(p, "w").write(s)
p = d + "/mldr.c"
s = open(p).read()
s = s.replace('		mldr_load_high = access("/System/Library/dyld/baked/map.txt", R_OK) == 0;', '		mldr_load_high = prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 2;')
open(p, "w").write(s)
if "mldr_load_high" not in s:
    old = """	else
		load(filename, 0, false, argv, &mldr_load_results);
#else"""
    assert old in s
    s = s.replace(old, """	else
	{
		// (started by one of Apple's programs: its system call filter is on this process already)
		mldr_load_high = prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 2;
		load(filename, 0, false, argv, &mldr_load_results);
	}
#else""", 1)
    old = "static bool have_inherited_nofile = false;\n"
    assert old in s
    s = s.replace(old, old + "int mldr_load_high;\n", 1)
    open(p, "w").write(s)
PY
# iokitd (Darling's IOKit, a program of Darling's own): under Apple's launchd, which does not speak Darling's
# bootstrap protocol, it makes its ports itself; clients reach it as the host's IO main port
python3 - "$D/src/external/iokitd/src/main.mm" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
if "own_port" not in s:
    old = """	ret = bootstrap_check_in(bootstrap_port, SERVICE_NAME, &g_masterPort);

	if (ret != KERN_SUCCESS)
	{"""
    assert old in s
    s = s.replace(old, """	ret = bootstrap_check_in(bootstrap_port, SERVICE_NAME, &g_masterPort);
	if (ret != KERN_SUCCESS)
		ret = own_port(&g_masterPort);

	if (ret != KERN_SUCCESS)
	{""", 1)
    old = """	ret = bootstrap_check_in(bootstrap_port, kIOPMServerBootstrapName, &g_powerManagementPort);

	if (ret != KERN_SUCCESS)
	{"""
    assert old in s
    s = s.replace(old, """	ret = bootstrap_check_in(bootstrap_port, kIOPMServerBootstrapName, &g_powerManagementPort);
	if (ret != KERN_SUCCESS)
		ret = own_port(&g_powerManagementPort);

	if (ret != KERN_SUCCESS)
	{""", 1)
    old = "int main(int argc, const char** argv)\n{"
    assert old in s
    s = s.replace(old, """// a port of its own, where launchd has none for it (a launchd that is not Darling's)
static kern_return_t own_port(mach_port_t* port)
{
	return mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, port);
}

""" + old, 1)
    open(p, "w").write(s)
PY
# ... with the services Apple's own programs look for (iokitd), and, with IOKITD_TRACE in its environment, what
# it is asked: every matching dictionary with how many services matched, and every IOServiceOpen
cp "$HERE/iokitd/AppleServices.mm" "$HERE/iokitd/MetalHost.h" "$D/src/external/iokitd/src/"
# (the routines iokitd does not have say so where its trace goes, not on a stdout nobody reads)
sed -i 's/printf("STUB called: %s\\n", __FUNCTION__)/fprintf(stderr, "iokitd: stub %s\\n", __FUNCTION__)/' "$D/src/external/iokitd/src/stubs.c" "$D/src/external/iokitd/src/stubs-powermanagement.c"
# (IOConnectSetNotificationPort, IOConnectGetService, IOServiceWaitQuiet and a class's superclass are iokitd's)
sed -i -E 's/^kern_return_t is_(io_connect_set_notification_port_64|io_connect_get_service|io_service_wait_quiet|io_object_get_superclass)$/kern_return_t unused_is_\1/' "$D/src/external/iokitd/src/stubs.c"
python3 - "$D/src/external/iokitd" <<'PY'
import sys
d = sys.argv[1]
p = d + "/CMakeLists.txt"
s = open(p).read()
if "AppleServices.mm" not in s:
    assert "	src/IOSurfaceRoot.mm\n" in s
    s = s.replace("	src/IOSurfaceRoot.mm\n", "	src/IOSurfaceRoot.mm\n	src/AppleServices.mm\n", 1)
    open(p, "w").write(s)
p = d + "/src/main.mm"
s = open(p).read()
if "registerAppleServices" not in s:
    old = "	IOPMrootDomain::registerSelf(registry);\n"
    assert old in s
    s = s.replace(old, old + "	registerAppleServices(registry);\n", 1)
    old = "static void discoverAllDevices();\n"
    assert old in s
    s = s.replace(old, old + "void registerAppleServices(ServiceRegistry* registry);\n", 1)
    open(p, "w").write(s)
# IORegistryEntryCreateIterator with kIORegistryIterateParents walks up (diskarbitrationd looks for a disk's storage
# device that way); iokitd walked down whatever was asked
p = d + "/src/IORegistryEntry.mm"
s = open(p).read()
old = "ioRegistryCreateIterator(e, plane, options, true, true);"
if old in s:
    s = s.replace(old, "ioRegistryCreateIterator(e, plane, options, true, !(options & kIORegistryIterateParents));")
    open(p, "w").write(s)
p = d + "/src/ServiceRegistry.mm"
s = open(p).read()
if "IOKITD_TRACE" not in s:
    old = """			matching.push_back(*it);
	}

	return matching;"""
    assert old in s
    s = s.replace(old, """			matching.push_back(*it);
	}
	if (getenv("IOKITD_TRACE"))
		fprintf(stderr, "iokitd: %zu match %s\\n", matching.size(), [[[criteria description] stringByReplacingOccurrencesOfString: @"\\n" withString: @" "] UTF8String]);

	return matching;""", 1)
    open(p, "w").write(s)
# Apple's programs get iokitd's IOSurfaceRoot; Darling's own is not registered beside it
p = d + "/src/main.mm"
s = open(p).read()
if "	IOSurfaceRoot::registerSelf(registry);\n" in s:
    s = s.replace("	IOSurfaceRoot::registerSelf(registry);\n", "", 1)
    open(p, "w").write(s)
# ... and every method called on a connection (IOConnectCallMethod), whatever the service
p = d + "/src/IOUserClientApple.mm"
s = open(p).read()
if "an answer out of line" not in s:
    # (An answer out of line: IOConnectCallMethod asks for any structure of more than 4096 bytes at an address of
    # its own, which a kernel fills. iokitd left such an answer unwritten and said nothing came back: a surface's
    # values, which the IOSurface framework always asks for with room for 16K, never arrived. The method gets a
    # buffer here, and what it wrote goes into the caller's memory, through /proc: the caller is a process of this
    # system like iokitd.)
    old = """	args.structureOutput = inband_output;
	args.structureOutputSize = *inband_outputCnt;
"""
    assert s.count(old) == 1
    s = s.replace(old, old + """	void* outOfLine = NULL; // an answer out of line
	if (ool_output && ool_output_size && *ool_output_size > sizeof(io_struct_inband_t) && *ool_output_size <= (64u << 20)
		&& (outOfLine = calloc(1, *ool_output_size)))
	{
		args.structureOutput = outOfLine;
		args.structureOutputSize = (uint32_t) *ool_output_size;
	}
""")
    old = """	*scalar_outputCnt = args.scalarOutputCount;
	*inband_outputCnt = args.structureOutputSize;
	*ool_output_size  = args.structureOutputDescriptorSize;
"""
    assert s.count(old) == 1
    s = s.replace(old, """	*scalar_outputCnt = args.scalarOutputCount;
	*inband_outputCnt = args.structureOutputSize;
	*ool_output_size  = args.structureOutputDescriptorSize;
	if (outOfLine)
	{
		uint32_t written = ret == kIOReturnSuccess ? args.structureOutputSize : 0;
		*inband_outputCnt = 0;
		*ool_output_size = 0;
		if (written)
		{
			char path[64];
			snprintf(path, sizeof(path), "/proc/%d/mem", (int) g_iokitCurrentCallerPID);
			int memory = open(path, O_WRONLY);
			ssize_t put = memory >= 0 ? pwrite(memory, outOfLine, written, (off_t) ool_output) : -1;
			if (memory >= 0)
				close(memory);
			if (put == (ssize_t) written)
				*ool_output_size = written;
			else
			{
				if (getenv("IOKITD_TRACE"))
					fprintf(stderr, "iokitd: an answer of %u bytes out of line did not reach process %d at 0x%llx\\n", written, (int) g_iokitCurrentCallerPID,
						(unsigned long long) ool_output);
				ret = kIOReturnVMError;
			}
		}
		free(outOfLine);
	}
""")
    for header in ("#include <fcntl.h>\n", "#include <unistd.h>\n"):
        if header not in s:
            s = header + s
    if '#include "iokitd.h"' not in s:
        s = '#include "iokitd.h"\n' + s
    open(p, "w").write(s)
    s = open(p).read()
if "IOKITD_TRACE" not in s:
    old = """	return connect_method(connection, MACH_PORT_NULL, NULL, 0, selector,
	    scalar_input, scalar_inputCnt, inband_input, inband_inputCnt, ool_input, ool_input_size,
	    inband_output, inband_outputCnt, scalar_output, scalar_outputCnt, ool_output, ool_output_size);
}
"""
    assert old in s
    s = s.replace(old, """	mach_msg_type_number_t asked_scalars = scalar_outputCnt ? *scalar_outputCnt : 0, asked_bytes = inband_outputCnt ? *inband_outputCnt : 0;
	kern_return_t traced = connect_method(connection, MACH_PORT_NULL, NULL, 0, selector,
	    scalar_input, scalar_inputCnt, inband_input, inband_inputCnt, ool_input, ool_input_size,
	    inband_output, inband_outputCnt, scalar_output, scalar_outputCnt, ool_output, ool_output_size);
	if (getenv("IOKITD_TRACE"))
	{
		IOObject* object = IOObject::lookup(connection);
		fprintf(stderr, "iokitd: call %s %u: in %u scalars (0x%llx 0x%llx), %u bytes, %llu out of line; out %u scalars, %u bytes; = 0x%x\\n",
			object ? object->className() : "?", selector, scalar_inputCnt, scalar_inputCnt > 0 ? (unsigned long long) scalar_input[0] : 0,
			scalar_inputCnt > 1 ? (unsigned long long) scalar_input[1] : 0, inband_inputCnt, (unsigned long long) ool_input_size,
			asked_scalars, asked_bytes, traced);
	}
	return traced;
}
""", 1)
    open(p, "w").write(s)
p = d + "/src/IOService.mm"
s = open(p).read()
if "IOKITD_TRACE" not in s:
    old = "	*result = s->newUserClient(connect_type, &client);\n"
    assert old in s
    s = s.replace(old, old + """	if (getenv("IOKITD_TRACE"))
		fprintf(stderr, "iokitd: open %s type %u = 0x%x\\n", s->className(), connect_type, *result);
""", 1)
    open(p, "w").write(s)
PY
# libkqueue's file watches (EVFILT_VNODE) call inotify directly, and on arm64 never got a watch (EINVAL, which
# libdispatch takes for a bug in its client: the iOS simulator's backboardd watches a file at start and stopped
# there, every ten seconds). Two reasons here, a third in patch-kernel.py (inotify_init): the system call numbers
# were x86-64's; and the call went through __linux_syscall(), declared with "..." and defined with seven fixed
# arguments, which on Darwin's arm64 ABI do not meet (variadic arguments go on the stack, the callee reads
# registers). (One for patches/darling-arm64's libkqueue.patch too.)
python3 - "$D/src/external/libkqueue/src/linux/vnode.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
if "vn_syscall(" not in s:
    if "VN_NR_inotify_add_watch" not in s:
        assert s.count("254 /* __NR_inotify_add_watch, x86-64 */") == 2 and s.count("255 /* __NR_inotify_rm_watch, x86-64 */") == 1
        s = s.replace("254 /* __NR_inotify_add_watch, x86-64 */", "VN_NR_inotify_add_watch")
        s = s.replace("255 /* __NR_inotify_rm_watch, x86-64 */", "VN_NR_inotify_rm_watch")
        at = s.index("\nstatic long\nvn_add_watch(") + 1
        s = s[:at] + """/* Linux's numbers for the two inotify calls made directly (not through Darling's, which would expand the path) */
#if defined(__aarch64__)
#define VN_NR_inotify_add_watch 27
#define VN_NR_inotify_rm_watch 28
#else
#define VN_NR_inotify_add_watch 254
#define VN_NR_inotify_rm_watch 255
#endif

""" + s[at:]
    end = "#define VN_NR_inotify_rm_watch 255\n#endif\n"
    assert s.count(end) == 1
    s = s.replace(end, end + """/* (called as the function it is defined as: its declaration is variadic) */
#define vn_syscall(nr, a, b, c) (((long (*)(int, long, long, long, long, long, long)) __linux_syscall)((nr), (long) (a), (long) (b), (long) (c), 0, 0, 0))
""")
    assert s.count("__linux_syscall(VN_NR_inotify_add_watch") == 2 and s.count("__linux_syscall(VN_NR_inotify_rm_watch, d->ifd, wd)") == 1
    s = s.replace("__linux_syscall(VN_NR_inotify_add_watch", "vn_syscall(VN_NR_inotify_add_watch")
    s = s.replace("__linux_syscall(VN_NR_inotify_rm_watch, d->ifd, wd)", "vn_syscall(VN_NR_inotify_rm_watch, d->ifd, wd, 0)")
    open(p, "w").write(s)
PY
# A process's exit status reaches whoever asked for it with its exit (EVFILT_PROC, NOTE_EXIT | NOTE_EXITSTATUS), the
# parent or not: on a Mac such a watcher's event carries the wait status (0xf for one ended by SIGTERM), here it
# carried neither the note nor a status ("TODO: get exit status"). CoreSimulator watches what it launches in a
# simulator that way; without the status xcodebuild never had its "death notice" for the application a UI test
# launched, waited 20 s ("Timed out waiting for some execution trackers to finish"), and did not end.
# darlingserver is not the parent either: it reads the status Linux keeps for the parent to collect (the last number
# of /proc/<pid>/stat, there while the process is a zombie), so one collected before the server looks says 0.
python3 - "$D/src/external" <<'PY'
import sys
root = sys.argv[1]
p = root + "/darlingserver/src/process.cpp"
s = open(p).read()
if "linuxExitStatus" not in s:
    old = "void DarlingServer::Process::notifyDead() {\n"
    assert s.count(old) == 1
    s = s.replace(old, """// The wait status of a process that has ended and has not been collected yet, as Darwin numbers signals; 0 when it
// cannot be read (collected already).
static int linuxExitStatus(pid_t pid) {
	char path[64];
	char line[1024];
	snprintf(path, sizeof(path), "/proc/%d/stat", (int) pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return 0;
	}
	ssize_t length = read(fd, line, sizeof(line) - 1);
	close(fd);
	if (length <= 0) {
		return 0;
	}
	line[length] = 0;
	// (the last field, exit_code: the fields before it follow the name in parentheses, which may hold anything)
	const char* last = strrchr(line, ' ');
	if (!last || !strrchr(line, ')') || last < strrchr(line, ')')) {
		return 0;
	}
	int status = atoi(last + 1);
	int signal = status & 0x7f;
	if (signal != 0 && signal != 0x7f) {
		// Linux's numbers to Darwin's, where they differ
		static const struct { int linux_number, darwin; } differ[] = { { 7, 10 }, { 10, 30 }, { 12, 31 }, { 16, 0 }, { 17, 20 }, { 18, 19 },
			{ 19, 17 }, { 20, 18 }, { 23, 16 }, { 29, 23 }, { 30, 0 }, { 31, 12 } };
		for (const auto& d: differ) {
			if (d.linux_number == signal) {
				status = (status & ~0x7f) | d.darwin;
				break;
			}
		}
	}
	return status;
}

""" + old, 1)
    old = "	// TODO: get exit status\n	_notifyListeningKqchannels(NOTE_EXIT, 0);\n"
    assert s.count(old) == 1
    s = s.replace(old, "	// (with its status, for the listeners that asked for one: Kqchan::Process leaves it out for the others)\n	_notifyListeningKqchannels(NOTE_EXIT | NOTE_EXITSTATUS, linuxExitStatus(_pid));\n", 1)
    if "#include <cstdlib>\n" not in s:
        assert s.count("#include <fcntl.h>\n") == 1
        s = s.replace("#include <fcntl.h>\n", "#include <fcntl.h>\n#include <cstdlib>\n", 1)
    open(p, "w").write(s)
p = root + "/darlingserver/src/kqchan.cpp"
s = open(p).read()
if "only for a listener that asked for the status" not in s:
    old = "			reply->data = event.data;\n			reply->fflags = event.events & savedFlags;\n"
    assert s.count(old) == 1
    s = s.replace(old, """			reply->data = event.data;
			reply->fflags = event.events & savedFlags;
			if ((event.events & NOTE_EXIT) && !(savedFlags & NOTE_EXITSTATUS)) {
				reply->data = 0; // (an exit's data is its status, only for a listener that asked for the status)
			}
""", 1)
    open(p, "w").write(s)
p = root + "/libkqueue/src/linux/proc.c"
s = open(p).read()
if "EV_EOF | EV_ONESHOT | EV_CLEAR" not in s:
    old = "dst->flags |= EV_EOF | EV_ONESHOT;"
    assert s.count(old) == 5 # (each way an exit is delivered)
    open(p, "w").write(s.replace(old, "dst->flags |= EV_EOF | EV_ONESHOT | EV_CLEAR; // (XNU's process knotes are EV_CLEAR: a Mac says 0x8031)"))
PY
# libkqueue: a stream socket that was never connected (Linux: hung up, for good) no longer spins its kqueue. Its
# hang-up is not an event on XNU and is dropped (x86Sim's change, for Network.framework, which registers before it
# connects); the knote was then armed again each time, and arming reports the hang-up again: the thread that waits
# on the kqueue never slept. The iOS simulator's testmanagerd has such a socket from launchd (its
# remote-automation socket, bound and not listening) and held a core as soon as it started. The knote is now armed
# once, edge-triggered and not one-shot, and left so until the socket has a real event or the program updates it.
python3 - "$D/src/external/libkqueue/src" <<'PY'
import sys
src = sys.argv[1]
p = src + "/common/private.h"
s = open(p).read()
if "KNFL_HANGUP_PARKED" not in s:
    old = "#define KNFL_KNOTE_DELETED   (0x10)  /* The knote object is no longer valid */\n"
    assert old in s
    open(p, "w").write(s.replace(old, old + "#define KNFL_HANGUP_PARKED   (0x20)  /* A never-connected socket's hang-up was dropped: armed edge-triggered */\n", 1))
for name in ("read", "write"):
    p = src + "/linux/" + name + ".c"
    s = open(p).read()
    if "KNFL_HANGUP_PARKED" in s:
        continue
    old = """            if (src->data.events & EPOLLONESHOT) {
                struct epoll_event rearm;
                memset(&rearm, 0, sizeof(rearm));
                rearm.events = src->data.events | EPOLLET;
                rearm.data.ptr = src;
                (void) epoll_ctl(src->kn_epollfd, EPOLL_CTL_MOD, src->kdata.kn_dupfd, &rearm);
            }
            return (0);
        }
    }
#endif
    kevent_int_to_64(&src->kev, dst);
"""
    assert s.count(old) == 1, name
    s = s.replace(old, """            /* (once: arming reports the hang-up again, and a socket that stays unconnected would be armed for ever.
             * Not one-shot, so the next report needs no arming, and edge-triggered, so there is none until the
             * socket changes) */
            if (!(src->kn_flags & KNFL_HANGUP_PARKED)) {
                struct epoll_event rearm;
                memset(&rearm, 0, sizeof(rearm));
                rearm.events = (src->data.events & ~EPOLLONESHOT) | EPOLLET;
                rearm.data.ptr = src;
                (void) epoll_ctl(src->kn_epollfd, EPOLL_CTL_MOD, src->kdata.kn_dupfd, &rearm);
                src->kn_flags |= KNFL_HANGUP_PARKED;
            }
            return (0);
        }
    }
    if (src->kn_flags & KNFL_HANGUP_PARKED) {
        /* a real event: the knote's own arming again (one with EV_DISPATCH or EV_ONESHOT is disabled or deleted
         * after this delivery, and armed with its own events when enabled) */
        src->kn_flags &= ~KNFL_HANGUP_PARKED;
        if (!(src->data.events & EPOLLONESHOT)) {
            struct epoll_event own;
            memset(&own, 0, sizeof(own));
            own.events = src->data.events;
            own.data.ptr = src;
            (void) epoll_ctl(src->kn_epollfd, EPOLL_CTL_MOD, src->kdata.kn_dupfd, &own);
        }
    }
#endif
    kevent_int_to_64(&src->kev, dst);
""", 1)
    # an update or an enable arms the knote with its own events
    for function in ("_knote_modify(struct filter", "_knote_enable(struct filter"):
        at = s.index("    struct epoll_event ev;\n", s.index(function))
        s = s[:at] + "    struct epoll_event ev;\n\n    kn->kn_flags &= ~KNFL_HANGUP_PARKED; /* armed with its own events below */\n" + s[at + len("    struct epoll_event ev;\n"):]
    open(p, "w").write(s)
PY
# How many processors there are: as many as this container may use, not as many as the machine under it has. A
# Mac VM with 6 processors says 6 (hw.ncpu, hw.activecpu, the commpage). Here the count was Linux's of the
# processors there are, whatever processors the container is held to (taskset, a cpuset) and whatever its share
# of them (cpu.max): 9 in a lease with a share of 8, and 9 with the boot held to 6. Bazel, make and Swift's build
# start that many jobs, more than there are processors to run them. The count is now one more than the highest
# number of the processors the process may run on (6 for processors 0 to 5), and boot.sh holds a boot to as many
# processors as its share. Both the server (host_info, which the sysctls read; the processors it lists) and mldr
# (the commpage) use it.
# Why the highest number and not how many: something here still goes by Linux's number of the processor a thread
# is on (not found yet). With a count of 8 and threads on processor 8, SpringBoard ended soon after the simulator's
# home screen, in two runs of two; held to processors 0 to 7 with the same count, and to 0 to 5 with 6, it ran.
python3 - "$D/src" <<'PY'
import sys
d = sys.argv[1]
HELPER = """
// (juicebox) the processors this container may use: those the process may run on (boot.sh holds a boot to as many
// as its cgroup's share)
%(decls)s
static unsigned int usable_cpus(void)
{
	static unsigned int cached;
	if (cached)
		return cached;
	unsigned long mask[16] = { 0 };
	unsigned int count = 0;
	// (one more than the highest processor's number: see above)
	if (sched_getaffinity(0, sizeof(mask), (void*) mask) == 0)
		for (unsigned int i = 0; i < 16; i++)
			if (mask[i])
				count = i * 8 * (unsigned int) sizeof(long) + 8 * (unsigned int) sizeof(long) - (unsigned int) __builtin_clzl(mask[i]);
	if (count == 0)
		count = (unsigned int) sysconf(_SC_NPROCESSORS_ONLN);
	if (count == 0)
		count = 1;
	if (count > 255)
		count = 255;
	cached = count;
	return count;
}
"""
p = d + "/external/darlingserver/duct-tape/src/host.c"
s = open(p).read()
if "usable_cpus" not in s:
    old = "#define LINUX_O_CLOEXEC 02000000\n"
    assert s.count(old) == 1
    s = s.replace(old, old + HELPER % { "decls": "int sched_getaffinity(int pid, unsigned long size, void* mask);" }, 1)
    old = """			basic_info->max_cpus = sysconf(_SC_NPROCESSORS_CONF);
			basic_info->avail_cpus = sysconf(_SC_NPROCESSORS_ONLN);
"""
    assert s.count(old) == 1
    s = s.replace(old, """			basic_info->max_cpus = usable_cpus();
			basic_info->avail_cpus = usable_cpus();
""", 1)
    old = "	*cached_core_count = count_online_cores(sysconf(_SC_NPROCESSORS_CONF));\n"
    assert s.count(old) == 1
    s = s.replace(old, old + "	if (*cached_core_count > usable_cpus())\n		*cached_core_count = usable_cpus();\n", 1)
    open(p, "w").write(s)
# (every count the server gives is this one: the processors of host_processor_info and of the processor set, and the
# load averages' divisor. With hw.ncpu 8 and nine processors listed, SpringBoard ended soon after the home screen.)
p = d + "/external/darlingserver/duct-tape/src/host.c"
s = open(p).read()
if "dtape_usable_cpus" not in s:
    old = "static void cache_core_count(void* context) {"
    assert s.count(old) == 1
    s = s.replace(old, "unsigned int dtape_usable_cpus(void) { return usable_cpus(); }\n\n" + old, 1)
    old = "			long ncpu = sysconf(_SC_NPROCESSORS_ONLN);\n"
    assert s.count(old) == 1
    s = s.replace(old, "			long ncpu = usable_cpus();\n", 1)
    open(p, "w").write(s)
p = d + "/external/darlingserver/duct-tape/src/processor.c"
s = open(p).read()
if "dtape_usable_cpus" not in s:
    old = "int get_nprocs_conf(void);\n"
    assert s.count(old) == 1
    s = s.replace(old, old + "unsigned int dtape_usable_cpus(void); // (host.c)\n", 1)
    assert s.count("	processor_count = get_nprocs_conf();") == 1 and s.count("	processor_avail_count = get_nprocs();") == 1
    assert s.count("		basic_info->processor_count = get_nprocs();") == 1
    s = s.replace("	processor_count = get_nprocs_conf();", "	processor_count = dtape_usable_cpus();", 1)
    s = s.replace("	processor_avail_count = get_nprocs();", "	processor_avail_count = dtape_usable_cpus();", 1)
    s = s.replace("		basic_info->processor_count = get_nprocs();", "		basic_info->processor_count = dtape_usable_cpus();", 1)
    open(p, "w").write(s)
p = d + "/startup/mldr/commpage.c"
s = open(p).read()
if "usable_cpus" not in s:
    old = "void commpage_setup(bool _64bit)"
    assert s.count(old) == 1
    s = s.replace(old, "#include <sched.h>\n" + HELPER % { "decls": "" } + "\n" + old, 1)
    assert s.count("sysconf(_SC_NPROCESSORS_CONF)") >= 1 and s.count("sysconf(_SC_NPROCESSORS_ONLN)") >= 1
    s = s.replace("sysconf(_SC_NPROCESSORS_CONF)", "usable_cpus()").replace("sysconf(_SC_NPROCESSORS_ONLN)", "usable_cpus()")
    s = s.replace("		count = (unsigned int) usable_cpus();\n", "		count = (unsigned int) sysconf(_SC_NPROCESSORS_ONLN);\n", 1)
    open(p, "w").write(s)
PY
# what a debugger needs of the kernel (lldb, PT_TRACE_ME): the emulation and darlingserver (patch-tracing.py)
python3 "$HERE/patch-tracing.py" "$D"
# darlingserver, when Linux gives a PID out again before the server has handled its earlier process's death
# (patch-pid-reuse.py)
python3 "$HERE/patch-pid-reuse.py" "$D"
# what a crash report needs of the kernel: launchd's reporter port given to each process (patch-crash.py)
python3 "$HERE/patch-crash.py" "$D"
# darlingserver: no call of a guest's ends the server (patch-guest-safety.py; docs/guest-safety.md)
python3 "$HERE/patch-guest-safety.py" "$D"
cd "$D/build" && ninja system_loader system_kernel mldr darlingserver darling iokitd 2>&1 | grep -E "error|FAILED|warning: unused" | head -15
# installed by rename: running processes keep the files they mapped
put() { cp "$1" "$2.new" && mv "$2.new" "$2"; }
put "$D/build/src/external/dyld/dyld" /usr/local/libexec/darling/usr/lib/dyld
K=$(find "$D/build/src/external/xnu" -name libsystem_kernel.dylib -type f | head -1)
[ -n "$K" ] && put "$K" /usr/local/libexec/darling/usr/lib/system/libsystem_kernel.dylib
bash "$HERE/build-applehost.sh" "$D"
put "$D/build/src/startup/mldr/mldr" /usr/local/libexec/darling/usr/libexec/darling/mldr
S=$(find "$D/build/src/external/darlingserver" -maxdepth 2 -name darlingserver -type f | head -1)
[ -n "$S" ] && put "$S" /usr/local/bin/darlingserver
L=$(find "$D/build/src/startup" -maxdepth 1 -name darling -type f | head -1)
[ -n "$L" ] && put "$L" /usr/local/bin/darling && chmod 4755 /usr/local/bin/darling
I=$(find "$D/build/src/external/iokitd" -maxdepth 1 -name iokitd -type f | head -1)
[ -n "$I" ] && put "$I" /usr/local/libexec/darling/usr/sbin/iokitd
# mtlvk, the GPU's host (x86Sim's, in the image as it comes): our changes to it (patches/mtlvk-*.patch), each once
# (one that is already there comes off cleanly in reverse, and is left).
# Without the imageblock size's command it answers "unknown command 23" and fails every command buffer that runs a
# blur or a glass kernel: an app icon rendered by actool then has its artwork and none of its shading. Without the
# readable VRAM target no app's Metal layer is composited in the simulator (its wallpaper among them).
X=${X86SIM:-$HOME/x86sim}
if [ -d "$X/linux/mtlvk/src" ]; then
	patched=
	for p in "$HERE"/patches/mtlvk-*.patch; do
		git -C "$X" apply --reverse --check "$p" 2>/dev/null && continue
		git -C "$X" apply "$p" || { echo "install.sh: $(basename "$p") does not apply to x86Sim's mtlvk" >&2; exit 1; }
		patched=1
	done
	if [ -n "$patched" ] || [ ! -x "$X/linux/mtlvk/target/release/mtlvk" ]; then
		(cd "$X/linux/mtlvk" && PATH="$HOME/.cargo/bin:$PATH" cargo build --release) || { echo "install.sh: mtlvk did not build" >&2; exit 1; }
	fi
fi
ls -la /usr/local/libexec/darling/usr/lib/dyld /usr/local/libexec/darling/usr/libexec/darling/mldr
