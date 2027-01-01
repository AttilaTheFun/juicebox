// applehost: Apple's own macOS userland on Darling's kernel emulation.
//
// A program of Apple's macOS itself (arm64e, from a restore image) needs Apple's dyld and Apple's dyld shared cache,
// which hold Apple's libSystem and call the kernel themselves (`svc #0x80`). mldr starts this program in its place
// (in a root with a baked cache, dscbake): an ordinary Darling program, with Darling's dyld, libSystem and the whole
// of Darling's XNU emulation, which never runs the Apple program's code as its own but serves it as its kernel. It
//
//   - maps the Apple program, Apple's dyld (/usr/lib/dyld's arm64e slice) and the baked cache where a Mac's kernel
//     has them;
//   - has Linux deliver every system call made from outside the kernel side's own code (a seccomp filter on the
//     caller's address) as a SIGSYS, whose handler runs the call in Darling's emulation and answers as XNU does;
//   - jumps to Apple's dyld with the stack XNU leaves a new process.
//
// Two sides in one process. The kernel side is this program, Darling's libraries (which dyld places above 2^46 for
// a program loaded there, as this one is), Darling's dyld (at 64 GB) and Linux's own libraries. The Apple side is
// everything else, below 2^46. Each thread has two identities: Apple's libpthread's (its TSD base, which Apple's
// code reads from the thread register) and the kernel side's (Linux's thread pointer, which glibc and Darling's
// libraries need, and a TSD of its own for Darling's libSystem). The thread register is switched at every crossing:
// the SIGSYS handler, Darling's signal handlers, and the entry of a new thread.
//
// The thread register: Apple's code reads its thread's TSD base from TPIDRRO_EL0, which Linux leaves zero. dscbake
// (and patch_code here, for images outside the cache) turned those reads into reads of TPIDR_EL0.
#include <dirent.h>
#include <fcntl.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// The commits this program was built from (build-applehost.sh). It is only read in the file, by tools/image/build-ci.sh's
// check: an image tested with an applehost of another commit has shown nothing about its own.
#ifndef APPLEHOST_BUILT_FROM
#define APPLEHOST_BUILT_FROM "juicebox unknown, Darling unknown"
#endif
__attribute__((used)) static const char built_from[] = "applehost built from " APPLEHOST_BUILT_FROM;

extern void _simple_dprintf(int fd, const char* format, ...);
extern void _thread_set_tsd_base(void* base);
extern uint64_t mach_absolute_time(void);
extern uint64_t mach_continuous_time(void);

// What Darling's libsystem_kernel gives applehost (patch-kernel.py): its emulation of XNU's system calls and Mach
// traps by number, the thread entry points registered with it, and the hooks of its signal handlers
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
	void (*thread_exit)(void); // gives back the calling thread's alternate signal stack (sigexc_thread_exit)
	int (*set_dyld_info)(unsigned long long address, unsigned long long length); // tells the server where dyld's image list is
	int (*started_suspended)(bool* suspended); // was the process spawned to start suspended?
	int (*get_tracer)(int* tracer);            // the process that traces this one, or 0
	void (**thread_ports)(int port);           // bsdthread_terminate's: the ending thread's port name given back
	void* (**user_state)(void* uc, void** call_uc); // a stopped thread's registers as a debugger sees them (user_state_hook)
	// the file this process runs, said once before it does, with its code directory's hash (four words; zeros: no signature) and
	// the status it has by its signature (0: the system's or the simulator's own), and where in the file the signature is: the
	// server holds them, and copies the signature aside when the file is opened for writing
	int (*set_program_file)(int fd, uint64_t hash0, uint64_t hash1, uint64_t hash2, uint64_t hash3, unsigned status, uint64_t offset, uint64_t length);
	// ... and a process's, the file open for reading, and whether it was opened for writing since (not 0: none was said)
	int (*program_file)(int pid, int* fd, uint64_t* hash0, uint64_t* hash1, uint64_t* hash2, uint64_t* hash3, unsigned* status, bool* written);
	// who answers for a process, as the server has it: its number (0: nobody), its version, and its program's file; `ended`: the
	// one that did has ended, and the last two are what it was. pid_version: the process's own, from its audit token (0: not known).
	// (not 0: there is no such process, or another has its number now)
	int (*responsible_process)(int pid, unsigned pid_version, bool with_file, int* responsible, unsigned* version, bool* ended, int* fd,
		uint64_t* hash0, uint64_t* hash1, uint64_t* hash2, uint64_t* hash3, unsigned* status);
	// that copy, by the program's file and the hash it had at its start (not 0: there is none)
	int (*program_signature)(int fd, uint64_t hash0, uint64_t hash1, uint64_t hash2, uint64_t hash3, int* signature);
};
extern const struct darling_applehost_interface* __darling_applehost_interface(void);
static const struct darling_applehost_interface* kernel;

// a Linux system call, made here (the emulation's own entry is private to it)
static long linux_syscall(long a1, long a2, long a3, long a4, long a5, long a6, int nr)
{
	register long x0 __asm__("x0") = a1;
	register long x1 __asm__("x1") = a2;
	register long x2 __asm__("x2") = a3;
	register long x3 __asm__("x3") = a4;
	register long x4 __asm__("x4") = a5;
	register long x5 __asm__("x5") = a6;
	register long x8 __asm__("x8") = nr;
	__asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8) : "memory");
	return x0;
}

#define BAKED "/System/Library/dyld/baked"
#define APPLE_DYLD_BASE 0x17e000000ULL
// The kernel side's code: from 2^46 up (this program, Darling's libraries, Linux's), and Darling's dyld at 64 GB
#define KERNEL_SIDE 0x400000000000ull
#define DARLING_DYLD_GB4 0x10

// Linux, arm64
#define LINUX_NR_rt_sigaction 134
#define LINUX_NR_prctl 167
#define LINUX_NR_gettid 178
#define LINUX_NR_fcntl 25
#define LOG_FD 200
#define LINUX_NR_dup3 24
#define LINUX_NR_close 57
#define LINUX_SIGSYS 31
#define LINUX_SA_SIGINFO 4
#define LINUX_SA_NODEFER 0x40000000
#define LINUX_NR_rt_sigprocmask 135
#define UC_SIGMASK 40
#define UC_STACK 16
#define LINUX_PR_SET_NO_NEW_PRIVS 38
#define LINUX_PR_SET_SECCOMP 22
#define LINUX_SECCOMP_MODE_FILTER 2
#define SECCOMP_RET_TRAP 0x00030000u
#define SECCOMP_RET_ALLOW 0x7fff0000u

struct linux_sigaction
{
	void* handler;
	unsigned long flags;
	void* restorer;
	unsigned long mask;
};

struct sock_filter
{
	uint16_t code;
	uint8_t jt, jf;
	uint32_t k;
};

struct sock_fprog
{
	uint16_t len;
	struct sock_filter* filter;
};

// the signal frame's registers (Linux arm64: ucontext's uc_mcontext is at 176)
struct linux_mcontext
{
	uint64_t fault_address;
	uint64_t x[31];
	uint64_t sp, pc, pstate;
};
#define MCONTEXT(uc) ((struct linux_mcontext*) ((char*) (uc) + 176))
#define PSTATE_C (1ull << 29)

// Each thread's two thread pointers
struct thread_entry
{
	long tid; // 0: free
	uint64_t native_tp;
	uint64_t apple_tsd;
	uint64_t* kernel_tsd; // the kernel side's TSD of the thread (Darling's libraries')
	uint32_t port;        // its Mach port's name
	uint64_t wq_self, wq_stack; // a workqueue thread: its pthread_t and stack, as it was first started with
	const void* in_call; // the call it is in (its saved registers): what a debugger sees, and the dump of waiting threads
	void* call_uc;        // ... and the trap's whole frame, when the call came as a SIGSYS (NULL: a direct call)
	uint64_t host_stack; // where the emulation's own stack for this thread starts (it grows down); 0: none
	uint64_t host_bottom; // ... and where that stack ends
	long pid; // the process's ID as this thread first asked (0: not yet). A fork's child is a new thread: asks anew
};

static void patch_image_text(const struct mach_header_64* mh, uint64_t slide);
static bool program_of(int pid, char* path, size_t room);
// What the server was told of a program when it started (program_open)
// (unknown: the server could not be asked, and then nothing is granted for it)
struct program_said { bool said; union { uint8_t hash[32]; uint64_t words[4]; }; unsigned status; bool written, unknown; };
static int program_open(int pid, struct program_said* said);
static long program_blob(int fd, const struct program_said* said, uint32_t magic, uint8_t* out, size_t room);
enum { ENTITLEMENTS_ROOM = 0x10000 };
static long packed_list(const uint8_t* der, size_t length, uint8_t* out, size_t room);
static void program_built_for(int fd, uint32_t platform_and_sdk[2]);
static int own_file = -1; // the program's, while it is made ready to start
static bool entitled(const char* name);
static uint32_t code_status(int pid, uint32_t before);
static uint32_t file_status(int fd, const char* path, uint32_t before, const struct program_said* said);

// Memory for one call. (Not a buffer of the program's under a lock: the child of a fork, or a signal's handler, would wait for ever for a
// thread that has it.)
static void* scratch(long length)
{
	long at = linux_syscall(0, length, 3 /* read, write */, 0x22 /* MAP_PRIVATE, MAP_ANONYMOUS */, -1, 0, 222 /* mmap */);
	return at > 0 ? (void*) at : NULL;
}
static void scratch_done(void* memory, long length)
{
	if (memory)
		linux_syscall((long) memory, length, 0, 0, 0, 0, 215 /* munmap */);
}

static uint8_t audit_mine[48];
static void audit_resolve(void);
static void audit_store(void);
static void audit_tell(void);
static uint32_t audit_port(int32_t session);
static int32_t audit_session_of(uint32_t port);
static void audit_enter(int32_t session);
static long audit_spawn(long nr, long* args);
struct surface_memory { uint64_t address[3], size[3]; };
static bool surface_open(uint32_t surface, int change, struct surface_memory* memory);
static uint32_t surface_connection;

// The root's mount flags as XNU gives them (f_flags of statfs): MNT_ROOTFS and MNT_LOCAL. The emulation's are Linux's
// translated, with neither; fseventsd takes the volume with MNT_ROOTFS for the one its event log is on and, finding
// none, never finishes starting ("No global disk logger state?!"): every FSEvents stream then waits and fails.
#define ROOT_MOUNT_FLAGS (0x4000u /* MNT_ROOTFS */ | 0x1000u /* MNT_LOCAL */)
static bool on_system_volume(const char* path);
static long named_descriptor(const char* path);
static bool descriptor_on_system_volume(long fd);
static bool audit_read(const char* name, uint8_t* info);
static long signature_blob(int fd, uint32_t magic, uint8_t* out, size_t room);
static bool switch_file(const char* name);
static uint64_t slice_offset(int fd);
static bool writable(uint64_t address, uint64_t length);
static bool code_directory_hash(int fd, uint8_t hash[32]);
static bool is_the_systems(const uint8_t* hash, uint64_t length);
static uint32_t big32(const uint8_t* p);
static void program_uuid(int pid, uint8_t* uuid);
static uint32_t program_platform(int pid);
static uint64_t program_offset(int pid);
extern unsigned char* CC_SHA1(const void* data, uint32_t length, unsigned char* digest);
extern unsigned char* CC_SHA256(const void* data, uint32_t length, unsigned char* digest);

// The emulation reads the calling thread's QoS from "its TSD" (when a workqueue thread parks), which is Apple's
// libpthread's to keep, in Apple's TSD: copied into the kernel side's at every crossing. (Not pthread_self: Darling's
// own libpthread, which the emulation locks its mutexes with, reads its thread structure through that slot. What the
// emulation's workqueue code hands back to start_wqthread from it is put right in the thread's entry.)
// Apple silicon's clock. mach_absolute_time on every Apple-silicon Mac counts a 24 MHz timer: a tick is 125/3 ns,
// which mach_timebase_info says, and which a good deal of Apple's code does not ask but knows (Swift's concurrency
// runtime turns a sleep's nanoseconds into ticks by multiplying with 3/125; so do others). The emulation's mach
// time is in nanoseconds, with a timebase of 1/1. Apple's programs are given the Mac's: where a mach time crosses
// to them it is turned into ticks, and where one comes from them, into nanoseconds (the two clock traps,
// mach_timebase_info, gettimeofday's mach time, mach_wait_until, the mk_timer calls, kevent's timers in mach
// time). tools/clocks.js, timers.js, dtime.js and dafter.js check the lot from inside. Before, every Swift
// Task.sleep ended at once: its deadline, 42 times too small, was long past (WallpaperAgent's watchdogs "timed
// out" in the millisecond they started, and it never got a wallpaper from its extensions).
static inline uint64_t apple_ticks(uint64_t nanoseconds)
{
	return (uint64_t) ((unsigned __int128) nanoseconds * 3 / 125);
}

// The time of day in the commpage, as XNU keeps it there (its commpage_set_timestamp: the tick of a moment, the
// seconds and the fraction of a second then, the fraction a tick adds and the ticks in a second). Apple's libc
// works gettimeofday out from it and the counter for up to a second after that moment, and calls the kernel only
// when there is none or it is older (libsyscall's __commpage_gettimeofday). mldr leaves it empty, so every
// gettimeofday, clock_gettime of the real-time clock and the like came here as a call, and each of those reads
// Linux's clock in its kernel: in a lease on the KVM kernel, whose clock is the physical counter, that read leaves
// the virtual machine. Swift's compiler asks some 850,000 times a compile, and spent 2.1 s of its 2.5 s there
// (2026-12-16, rules_applejuice spike 1). Published at each such call, as XNU publishes it at each tick of its
// clock: the moment's tick is the program's own (the counter and the commpage's timebase offset, as mldr set them),
// and only where the program reads the counter itself (the user timebase), as on every Apple-silicon Mac.
#define COMMPAGE_RW 0xFFFFFC000ull
#define COMMPAGE_RO 0xFFFFF4000ull
#define LINUX_NR_mprotect 226
#define LINUX_NR_clock_gettime 113
// The commpage is the process's own (mldr maps both copies MAP_PRIVATE | MAP_ANONYMOUS, and fork copies them): only
// this process's threads write it, one at a time (time_of_day_publishing), and a forked child starts with the flag
// clear (the fork case below), whatever its parent's threads were doing.
static volatile int time_of_day_publishing;
static void publish_time_of_day(void)
{
	// Only where the program reads the counter itself (mldr sets the user timebase only on a 24 MHz counter: every
	// Apple-silicon Mac's, which Apple's code takes for granted, see apple_ticks), and only at the counter's own
	// rate: on a counter of another rate nothing is published, and libc keeps asking.
	uint64_t frequency;
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
	if (frequency != 24000000 || *(volatile uint8_t*) (COMMPAGE_RW + 0x090) != 1 /* _COMM_PAGE_USER_TIMEBASE: USER_TIMEBASE_SPEC */)
		return;
	if (__atomic_exchange_n(&time_of_day_publishing, 1, __ATOMIC_ACQUIRE))
		return; // (another thread is publishing the same moment, near enough)
	struct { long sec, nsec; } real;
	uint64_t before, after;
	__asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(before));
	long r = linux_syscall(0 /* CLOCK_REALTIME */, (long) &real, 0, 0, 0, 0, LINUX_NR_clock_gettime);
	__asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(after));
	if (r == 0 && real.sec >= 0)
	{
		const uint64_t ticks_per_sec = frequency;
		uint64_t tick = before + (after - before) / 2 + *(volatile uint64_t*) (COMMPAGE_RW + 0x088 /* _COMM_PAGE_TIMEBASE_OFFSET */);
		uint64_t frac = (uint64_t) (((unsigned __int128) (uint64_t) real.nsec << 64) / 1000000000u);
		uint64_t scale = (uint64_t) (((unsigned __int128) 1 << 64) / ticks_per_sec);
		const uint64_t pages[2] = { COMMPAGE_RW, COMMPAGE_RO };
		for (int i = 0; i < 2; i++)
		{
			if (linux_syscall((long) pages[i], 0x1000, 3 /* PROT_READ | PROT_WRITE */, 0, 0, 0, LINUX_NR_mprotect) != 0)
				continue;
			volatile uint64_t* data = (volatile uint64_t*) (pages[i] + 0x120); // _COMM_PAGE_NEWTIMEOFDAY_DATA
			data[0] = 0;
			__asm__ volatile("dmb ish" ::: "memory");
			data[1] = (uint64_t) real.sec;
			data[2] = frac;
			data[3] = scale;
			data[4] = ticks_per_sec;
			__asm__ volatile("dmb ish" ::: "memory");
			data[0] = tick;
			linux_syscall((long) pages[i], 0x1000, 1 /* PROT_READ */, 0, 0, 0, LINUX_NR_mprotect);
		}
	}
	__atomic_store_n(&time_of_day_publishing, 0, __ATOMIC_RELEASE);
}

static inline uint64_t apple_nanoseconds(uint64_t ticks)
{
	unsigned __int128 ns = (unsigned __int128) ticks * 125 / 3;
	return ns > UINT64_MAX ? UINT64_MAX : (uint64_t) ns; // ("never" stays never)
}

// (a list of kevents as a program hands it in: timers whose time is in mach time, NOTE_MACHTIME, with their leeway)
static void timers_to_nanoseconds(void* list, long count)
{
	uint64_t* event = (uint64_t*) list;
	for (long i = 0; event && i < count && i < 4096; i++, event += 9)
	{
		if ((int16_t) event[1] != -7 /* EVFILT_TIMER */ || !((uint32_t) event[3] & 0x100 /* NOTE_MACHTIME */))
			continue;
		event[4] = apple_nanoseconds(event[4]); // (data: the time, or the interval)
		event[6] = apple_nanoseconds(event[6]); // (ext[1]: the leeway)
	}
}

// (the same for kevent and kevent64, whose events have the filter, flags and fflags in the second word and the time in
// the third, and kevent64's the leeway in the sixth. Left in ticks, taken for nanoseconds, an absolute deadline was
// long past, and the timer fired at once.)
static void small_timers_to_nanoseconds(uint64_t* event, long count, long words)
{
	for (long i = 0; i < count; i++, event += words)
	{
		if ((int16_t) event[1] != -7 /* EVFILT_TIMER */ || !((uint32_t) (event[1] >> 32) & 0x100 /* NOTE_MACHTIME */))
			continue;
		event[2] = apple_nanoseconds(event[2]);
		if (words == 6)
			event[5] = apple_nanoseconds(event[5]);
	}
}

// What ends a process from here, or ends process 1, said where it outlives the container's boot: the lease's own
// /tmp/applehost-last-words.log (a boot that dies in its first seconds otherwise leaves nothing: launchd's standard
// error goes nowhere).
static void last_words(const char* format, ...)
{
	char line[512];
	va_list list;
	va_start(list, format);
	int n = vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	if (n <= 0)
		return;
	if (n > (int) sizeof(line) - 1)
		n = sizeof(line) - 1;
	long fd = linux_syscall(-100, (long) "/tmp/applehost-last-words.log", 02101 /* write, create, append */, 0644, 0, 0, 56 /* openat */);
	if (fd < 0)
		return;
	linux_syscall(fd, (long) line, n, 0, 0, 0, 64 /* write */);
	linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
}

static inline void mirror_tsd(const struct thread_entry* t)
{
	const uint64_t* apple = (const uint64_t*) t->apple_tsd;
	if (t->kernel_tsd && apple[0])
		t->kernel_tsd[4] = apple[4];
}
#define THREADS 4096
#define HOST_STACK_SIZE 0x80000ull // (the emulation's stack of a thread: see serve_call)
static struct thread_entry threads[THREADS];
static uint64_t zero_tsd[512]; // a thread's TSD before its libpthread sets one: reads answer zero

static bool verbose;
static int log_fd = 2; // the process's stderr as it was at exec: Apple's code may point 2 elsewhere (dyld does, for process 1)
// a whole line in one write: threads' lines stay apart
static void log_line(const char* format, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) log_line(__VA_ARGS__)
static int trace_pid;
static bool trace_terse; // a trace asked for by the root: without the system calls, which are too many to read across processes
static uint64_t cache_base, cache_size;
static uint64_t cache_inode; // the baked cache's main file, as the cache's dynamic data names it
static char os_build[32]; // the root's ProductBuildVersion
static bool keep_stderr;
static bool log_shared;

static inline uint64_t get_tp(void)
{
	uint64_t tp;
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(tp));
	return tp;
}

static inline void set_tp(uint64_t tp)
{
	__asm__ volatile("msr tpidr_el0, %0" : : "r"(tp));
}

static void log_line(const char* format, ...)
{
	char line[1200];
	va_list list;
	va_start(list, format);
	int n = vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	if (n > (int) sizeof(line) - 1)
		n = sizeof(line) - 1;
	if (log_shared && n > 11 && n < (int) sizeof(line) - 16 && memcmp(line, "applehost: ", 11) == 0)
	{
		// in the file that every process of the root writes: whose line it is
		char named[1200];
		int m = snprintf(named, sizeof(named), "applehost[%d]: ", trace_pid);
		memcpy(named + m, line + 11, n - 11);
		linux_syscall(log_fd, (long) named, m + n - 11, 0, 0, 0, 64 /* write */);
		return;
	}
	if (n > 0)
		linux_syscall(log_fd, (long) line, n, 0, 0, 0, 64 /* write */);
}

// The table of threads, by Linux thread ID. An entry is given back when its thread ends (thread_release, from
// bsdthread_terminate) and is then a slot that was used (-1), which a search goes past and a new thread may take;
// a thread that ended some other way (a workqueue thread that timed out in the emulation, a parent's threads in a
// fork's child) is found out when the table has no room left (threads_sweep). Before, nothing was ever given back:
// a process ended with "too many threads" at the 4097th thread of its life (tools/threads/own-stack.c).
static void thread_release(struct thread_entry* t)
{
	t->native_tp = t->apple_tsd = t->wq_self = t->wq_stack = t->host_stack = t->host_bottom = 0;
	t->pid = 0;
	t->kernel_tsd = NULL;
	t->port = 0;
	t->in_call = NULL;
	t->call_uc = NULL;
	__atomic_store_n(&t->tid, -1, __ATOMIC_SEQ_CST);
}

static int threads_sweep(long self)
{
	int freed = 0;
	long pid = linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */);
	for (unsigned i = 0; i < THREADS; i++)
	{
		long tid = threads[i].tid;
		if (tid > 0 && tid != self && linux_syscall(pid, tid, 0, 0, 0, 0, 131 /* tgkill */) == -3 /* ESRCH */)
		{
			thread_release(&threads[i]);
			freed++;
		}
	}
	return freed;
}

static struct thread_entry* thread_entry(long tid, bool make)
{
	for (int attempt = 0; attempt < 2; attempt++)
	{
		struct thread_entry* used = NULL;
		unsigned i = (unsigned) (((unsigned long) tid * 0x9E3779B97F4A7C15ul) >> 52);
		for (unsigned n = 0; n < THREADS; n++, i = (i + 1) % THREADS)
		{
			if (threads[i].tid == tid)
				return &threads[i];
			if (threads[i].tid == -1 && !used)
				used = &threads[i];
			if (threads[i].tid == 0)
			{
				if (!make)
					return NULL;
				long expected = -1;
				if (used && __atomic_compare_exchange_n(&used->tid, &expected, tid, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
					return used;
				expected = 0;
				if (__atomic_compare_exchange_n(&threads[i].tid, &expected, tid, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
					return &threads[i];
			}
		}
		if (!make)
			return NULL;
		long expected = -1;
		if (used && __atomic_compare_exchange_n(&used->tid, &expected, tid, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
			return used;
		// no room: the threads that are gone without a word
		if (attempt || !threads_sweep(tid))
			break;
	}
	return NULL;
}

// ---------------------------------------------------------------------------------------------------------------------
// System calls from Apple's code

// XNU's numbers
#define HOST_PAGE 0x1000ull
#define SYS_fork 2
#define SYS_pipe 42
#define SYS_msync 65
#define SYS_vfork 66
#define SYS_getpid 20
#define SYS_munmap 73
#define SYS_setsid 147
#define SYS___sysctl 202
#define SYS_audit_session_self 428
#define SYS_coalition 458
#define SYS_coalition_info 459
#define SYS_coalition_ledger 532
#define SYS_dup2 90
#define SYS_fsctl 242
#define SYS_ffsctl 245
#define FSIOC_GET_GRAFT_INFO 0xc0104a66ul // _IOWR('J', 102, fsioc_get_graft_info_t)
#define SYS_mprotect 74
#define SYS_madvise 75
#define SYS_crossarch_trap 38
#define SYS_shared_region_check_np 294
#define SYS_proc_info 336
#define SYS___mac_syscall 381
#define SYS_ulock_wait 515
#define SYS_ulock_wake 516
#define SYS_objc_bp_assist_cfg_np 535
#define SYS_ulock_wait2 544
#define ULF_NO_ERRNO 0x01000000
#define SYS_map_with_linking_np 550
#define PROC_INFO_CALL_SET_DYLD_IMAGES 15
#define AMFI_CHECK_DYLD_POLICY_SELF 0x5a
#define PLATFORM_SYSCALL 0x80000000u
#define MACH_ARM_TRAP_ABSTIME (-3)
#define MACH_ARM_TRAP_CONTTIME (-4)

typedef long (*call9)(long, long, long, long, long, long, long, long, long);

// Permission bits. Every Mac process is Linux's root, which may do anything to any file. The calls that open, make,
// remove and change files are made as the Mac's effective user, for people's accounts (501 on: the emulation's
// __files_have_owners, which says why not the services'), and only those: what the emulation does for itself (its
// memory through /proc/self/mem, its server's socket) stays root's.
static bool as_the_user(long nr)
{
	switch (nr)
	{
	case 5: case 277: case 398: case 463: case 464: // open, open_extended, open_nocancel, openat, openat_nocancel
	case 216: case 441: case 484: // open_dprotected_np, guarded_open_np, guarded_open_dprotected_np
	case 9: case 471: case 10: case 472: // link, linkat, unlink, unlinkat
	case 128: case 465: case 488: // rename, renameat, renameatx_np
	case 136: case 292: case 475: case 137: // mkdir, mkdir_extended, mkdirat, rmdir
	case 57: case 474: case 58: case 473: // symlink, symlinkat, readlink, readlinkat
	case 15: case 124: case 282: case 283: case 467: // chmod, fchmod, chmod_extended, fchmod_extended, fchmodat
	case 16: case 123: case 364: case 468: // chown, fchown, lchown, fchownat
	case 200: case 138: case 139: // truncate, utimes, futimes
	case 34: case 35: // chflags, fchflags
	case 14: case 132: case 553: case 554: case 104: // mknod, mkfifo, mkfifoat, mknodat, bind (a socket's file)
	case 33: case 466: case 284: // access, faccessat, access_extended
	case 338: case 340: case 470: case 341: case 342: // stat64, lstat64, fstatat64, stat64_extended, lstat64_extended
	case 188: case 190: case 469: case 217: case 218: // stat, lstat, fstatat, statv, lstatv
	case 220: case 228: case 476: // getattrlist, fgetattrlist, getattrlistat
	case 221: case 229: case 524: // setattrlist, fsetattrlist, setattrlistat
	case 234: case 236: case 238: case 240: // getxattr, setxattr, removexattr, listxattr
	case 237: case 239: // fsetxattr, fremovexattr
	case 462: case 517: case 223: // clonefileat, fclonefileat, exchangedata
	case 12: // chdir
	case 526: // fmount (the app's folder has to be readable by the user)
		return true;
	}
	return false;
}

#define LINUX_NR_setfsuid 151
#define LINUX_NR_setfsgid 152
#define LINUX_NR_setgroups 159
static long bsd(long nr, long* a)
{
	if (nr <= 0 || nr >= (long) kernel->bsd_count || !kernel->bsd_table[nr])
	{
		LOG("applehost: BSD system call %ld is not emulated\n", nr);
		return -78; // ENOSYS
	}
	call9 call = (call9) kernel->bsd_table[nr];
	if (as_the_user(nr))
	{
		const long uid = ((call9) kernel->bsd_table[25 /* geteuid */])(0, 0, 0, 0, 0, 0, 0, 0, 0);
		if (uid >= 501 && uid < 0x7fffffff)
		{
			const long gid = ((call9) kernel->bsd_table[43 /* getegid */])(0, 0, 0, 0, 0, 0, 0, 0, 0);
			int groups[16];
			const long count = ((call9) kernel->bsd_table[79 /* getgroups */])(16, (long) groups, 0, 0, 0, 0, 0, 0, 0);
			if (count >= 0)
				linux_syscall(count, (long) groups, 0, 0, 0, 0, LINUX_NR_setgroups);
			// (each answers the one before: root, or the user, when a signal's handler makes a call inside another)
			const long old_gid = linux_syscall(gid, 0, 0, 0, 0, 0, LINUX_NR_setfsgid);
			const long old_uid = linux_syscall(uid, 0, 0, 0, 0, 0, LINUX_NR_setfsuid);
			const long ret = call(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
			linux_syscall(old_uid, 0, 0, 0, 0, 0, LINUX_NR_setfsuid);
			linux_syscall(old_gid, 0, 0, 0, 0, 0, LINUX_NR_setfsgid);
			return ret;
		}
	}
	return call(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
}

static long mach(long nr, long* a)
{
	if (nr <= 0 || nr >= (long) kernel->mach_count || !kernel->mach_table[nr])
	{
		LOG("applehost: Mach trap %ld is not emulated\n", nr);
		return 0x10000003; // MACH_SEND_INVALID_DEST, what an unknown trap answers
	}
	return ((call9) kernel->mach_table[nr])(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
}

// Where XNU puts a process's memory: low, from the bottom of its address space up. Apple's malloc (xzone) counts on
// it: its table of segments covers the first few hundred GB only. Linux places a mapping without an address near
// 2^46 (bottom-up layout) or 2^48, so the allocations malloc makes (the vm_allocate and vm_map traps, and
// mach_vm_map's MIG routine for anonymous memory) are placed here instead: next fit, from 128 GB to 448 GB.
#define LINUX_NR_mmap 222
#define LINUX_MAP_PRIVATE_ANON_NOREPLACE (0x02 | 0x20 | 0x100000)
#define LOW_START 0x2000000000ull
#define LOW_END 0x7000000000ull
#define VM_FLAGS_ANYWHERE 1
#define KERN_SUCCESS 0
#define KERN_NO_SPACE 3
#define MACH_TRAP_vm_allocate 10
#define MACH_TRAP_vm_map 15
#define MACH_TRAP_task_self 28
static uint64_t low_cursor = LOW_START;
// A probe (diagnostic): <root>/private/var/db/applehost-probe names an address of the program (hex) whose instruction, a
// register move, is replaced by a system call instruction; the trap handler says what the registers point to there,
// does the move, and goes on.
static uint64_t probe_addresses[4];
static uint32_t probe_instructions[4];
static struct { int reg; long off1, off2; } probe_fields[8]; // lines "reg off [off]": the string at *(x[reg] + off) (or *(*(x[reg] + off) + off))
static int probe_field_count;
static char watch_pattern[128];
static uint64_t watch_at[16]; // where the watched string was last found
static int watch_found;
static bool watch_direct;     // the addresses are a probe's: read directly
static long watch_last[4];   // the call before: its number and first arguments
static long watch_every = 50, watch_closely_from;
static struct low_range
{
	uint64_t address, size;
} low_ranges[1024]; // (for find_in_heap)
static unsigned low_count;

static uint64_t hex(const char** p);

// A diagnostic: where a string is in the program's memory (the memory low_map gave it), with what surrounds it. Read
// through /proc/self/mem, which answers an error for memory that is gone.
static int find_in_heap(const char* pattern, bool quiet)
{
	long fd = linux_syscall(-100, (long) "/proc/self/mem", 0x80000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
	if (fd < 0)
		return -1;
	static char chunk[0x10000 + 64];
	size_t length = strlen(pattern);
	bool at_end = length > 1 && pattern[length - 1] == '$'; // "...$": only where the string ends there
	if (at_end)
		length--;
	// every mapping of the Apple side that is not the dyld cache, from /proc/self/maps
	static char maps[512 * 1024];
	long mfd = linux_syscall(-100, (long) "/proc/self/maps", 0, 0, 0, 0, 56 /* openat */);
	long total = 0, got;
	while (mfd >= 0 && total < (long) sizeof(maps) - 1 && (got = linux_syscall(mfd, (long) maps + total, sizeof(maps) - 1 - total, 0, 0, 0, 63 /* read */)) > 0)
		total += got;
	if (mfd >= 0)
		linux_syscall(mfd, 0, 0, 0, 0, 0, 57);
	maps[total > 0 ? total : 0] = 0;
	int found = 0;
	for (const char* line = maps; *line && found < 40;)
	{
		const char* p = line;
		uint64_t start = hex(&p);
		p++;
		uint64_t end = hex(&p);
		const char* next = strchr(line, '\n');
		line = next ? next + 1 : line + strlen(line);
		if (start >= KERNEL_SIDE || end - start > (1ull << 30) || (start >= cache_base && start < cache_base + cache_size) || p[1] != 'r')
			continue;
		for (uint64_t at = start; at < end && found < 40; at += 0x10000)
		{
			long n = linux_syscall(fd, (long) chunk, sizeof(chunk), (long) at, 0, 0, 67 /* pread64 */);
			for (long j = 0; j + (long) length + 24 <= n && j < 0x10000; j++)
				if (chunk[j] == pattern[0] && memcmp(chunk + j, pattern, length) == 0 && (!at_end || chunk[j + length] == 0))
				{
					char text[49];
					for (int k = 0; k < 48; k++)
					{
						char c = chunk[j + k];
						text[k] = c >= 32 && c < 127 ? c : c == 0 ? '.' : '?';
					}
					text[48] = 0;
					if (!quiet)
						LOG("applehost:   memory 0x%llx: %s\n", at + j, text);
					if (found < 16)
						watch_at[found] = at + j;
					found++;
				}
		}
	}
	linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
	return found;
}

static long low_map(uint64_t* address, uint64_t size, uint64_t mask, int prot)
{
	size = (size + HOST_PAGE - 1) & ~(HOST_PAGE - 1);
	mask |= HOST_PAGE - 1;
	if (size == 0 || size > LOW_END - LOW_START)
		return KERN_NO_SPACE;
	for (int tries = 0; tries < 100000; tries++)
	{
		uint64_t cursor = __atomic_load_n(&low_cursor, __ATOMIC_RELAXED);
		uint64_t candidate = (cursor + mask) & ~mask;
		if (candidate + size > LOW_END)
			candidate = (LOW_START + mask) & ~mask;
		if (!__atomic_compare_exchange_n(&low_cursor, &cursor, candidate + size, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
			continue;
		long r = linux_syscall((long) candidate, (long) size, prot & 7, LINUX_MAP_PRIVATE_ANON_NOREPLACE, -1, 0, LINUX_NR_mmap);
		if (r == (long) candidate)
		{
			*address = candidate;
			unsigned n = __atomic_fetch_add(&low_count, 1, __ATOMIC_RELAXED);
			if (n < sizeof(low_ranges) / sizeof(low_ranges[0]))
				low_ranges[n] = (struct low_range) { candidate, size };
			return KERN_SUCCESS;
		}
		if (r > 0 || r < -4095)
			linux_syscall(r, (long) size, 0, 0, 0, 0, 215); // munmap: a kernel that took the address as a hint
		// taken: on from there
	}
	return KERN_NO_SPACE;
}

// mach_vm_map's MIG routine (4811) for anonymous memory in this task, answered here; false: not that, send it on
static uint32_t task_self_name;

static bool mach_vm_map_request(uint32_t* message, uint32_t id, uint32_t remote, uint32_t local, uint32_t send_size)
{
	if (id != 4811 || send_size != 100 || !task_self_name || remote != task_self_name || message[7] != 0)
		return false;
	uint64_t size, mask;
	memcpy(&size, &message[14], 8);
	memcpy(&mask, &message[16], 8);
	uint32_t flags = message[18], cur_protection = message[22];
	if (!(flags & VM_FLAGS_ANYWHERE))
		return false;
	uint64_t address = 0;
	long kr = low_map(&address, size, mask, (int) cur_protection);
	// the reply, as it would arrive: on the reply port, NDR record, return code, address
	message[0] = 0x1200; // local port: a send-once right
	message[1] = 44;
	message[2] = 0;
	message[3] = local;
	message[4] = 0;
	message[5] = 4911;
	message[6] = 0;
	message[7] = 1;
	message[8] = (uint32_t) kr;
	memcpy(&message[9], &address, 8);
	return true;
}

// thread_get_state for the calling thread itself (message 3603; S77): darlingserver knows a thread's registers only once
// the thread has been stopped, and answered with zeros. They are here, in the trap's frame, and a Mac gives just those:
// the pc after mach_msg2_trap's svc, x16 its number. (Only by this trap with the send and the receive in one, as the
// library's call makes it: a Mac ends a program that sends the message with the older one.) The other flavors, and
// other threads, are darlingserver's to answer.
#define FLAVOR_unified 1
#define FLAVOR_thread64 6
#define FLAVOR_neon64 17
#define FPSIMD_MAGIC 0x46508001u
// (own_port is 0 for a process's first thread, which has no thread of the kernel side's to know it from: then the kernel
// side is asked, and the send right that comes with its answer given back)
static bool own_registers(const long* a, const struct linux_mcontext* mc, bool trap, uint32_t own_port)
{
	uint32_t* message = (uint32_t*) a[0];
	const uint64_t options = a[1];
	const uint32_t id = (uint32_t) ((uint64_t) a[4] >> 32), send_size = (uint32_t) ((uint64_t) a[2] >> 32);
	const uint32_t remote = (uint32_t) a[3], local = (uint32_t) ((uint64_t) a[3] >> 32), room = (uint32_t) a[6];
	if (id != 3603 || !message || send_size != 40 || (options & 3) != 3
			|| (options & 0x0000000100000000ull /* MACH64_MSG_VECTOR */) || ((uint32_t) a[2] & 0x1f) != 19 /* MACH_MSG_TYPE_COPY_SEND */)
		return false;
	if (!own_port && task_self_name)
	{
		long none[9] = { 0 };
		own_port = (uint32_t) mach(27 /* thread_self */, none);
		long release[9] = { task_self_name, own_port };
		mach(18 /* mach_port_deallocate */, release);
	}
	if (!own_port || remote != own_port)
		return false;
	const uint32_t flavor = message[8], asked = message[9];
	uint32_t state[132], count, *at = state;
	if (flavor == FLAVOR_thread64 || flavor == FLAVOR_unified)
	{
		count = flavor == FLAVOR_unified ? 70 : 68;
		if (flavor == FLAVOR_unified)
		{
			*at++ = FLAVOR_thread64;
			*at++ = 68;
		}
		memcpy(at, mc->x, 31 * 8);
		memcpy(at + 62, &mc->sp, 8);
		memcpy(at + 64, &mc->pc, 8);
		at[66] = (uint32_t) mc->pstate;
		at[67] = 1; // __DARWIN_ARM_THREAD_STATE64_FLAGS_NO_PTRAUTH, an arm64 program's
	}
	else if (flavor == FLAVOR_neon64 && trap)
	{
		// (Linux's records after the general registers, on a 16-byte boundary: { magic, size }; the vector registers'
		// is { fpsr, fpcr, v0 to v31 }, always there)
		const uint32_t* record = (const uint32_t*) (((uint64_t) (mc + 1) + 15) & ~15ull);
		while (record[0] && record[0] != FPSIMD_MAGIC && record[1])
			record = (const uint32_t*) ((const char*) record + record[1]);
		if (record[0] != FPSIMD_MAGIC)
			return false;
		count = 132;
		memcpy(state, record + 4, 512);
		state[128] = record[2];
		state[129] = record[3];
		state[130] = state[131] = 0;
	}
	else
		return false;
	if (asked < count || room < 40 + 4 * count + 8)
		return false; // darlingserver's error
	message[0] = 0x1200; // the reply, as it would arrive (mach_vm_map_request)
	message[1] = 40 + 4 * count;
	message[2] = 0;
	message[3] = local;
	message[4] = 0;
	message[5] = 3703;
	message[6] = 0;
	message[7] = 1;
	message[8] = 0;
	message[9] = count;
	memcpy(&message[10], state, 4 * count);
	return true;
}

// mach_msg2_trap (macOS 13's mach_msg): the message's header travels in registers and the options are 64 bits wide.
// Darling's emulation has the trap it replaced, mach_msg_overwrite_trap, which reads the header from the message.
#define MACH_TRAP_vm_deallocate 12
#define MACH_TRAP_vm_protect 14
#define MACH_TRAP_mach_msg_overwrite 32
#define MACH_TRAP_mach_msg2 47
#define MACH64_SEND_MSG 1ull
#define MACH64_MSG_VECTOR 0x0000000100000000ull

struct mach_msg_vector
{
	uint64_t data, rcv_addr;
	uint32_t send_size, rcv_size;
};

// A message and its answer, to the end: a signal interrupts the send (it is sent again) or the wait for the answer (only
// that is waited for again). For what applehost asks itself, and for the program's calls whose answers it changes on the way:
// libsystem would do the same, but by a second call that only receives, which nobody here takes for the answer of the
// first. A buffer of the GPU's made while a signal came had no address (its assertion ended the program), and a
// submission's results were copied back before it was done. The program's handlers run in between, as in any call.
// (A call with a timeout gets its whole time again after a signal, where libsystem's second call does the same: signals
// that keep coming can hold it past its time.)
static long mach_msg_whole(long* args)
{
	for (;;)
	{
		long result = mach(MACH_TRAP_mach_msg_overwrite, args);
		if (result == 0x10004005 /* MACH_RCV_INTERRUPTED */)
		{
			args[1] &= ~1l; // (MACH_SEND_MSG)
			args[2] = 0;
		}
		else if (result != 0x10000007 /* MACH_SEND_INTERRUPTED */)
			return result;
	}
}

// A piece of a connection's memory, from iokitd, mapped here: iokitd lends it as a file (io_connect_client_memory,
// Darling's own routine 3100, answers a fileport and the size). The IOKit result; the address and size on success.
static long client_memory(uint32_t connection, uint32_t reply_port, uint32_t memory_type, uint64_t* address, uint64_t* size)
{
	uint32_t ask[20] = { 0x1513, 36, connection, reply_port, 0, 3100, 0, 1, memory_type };
	long ask_args[9] = { (long) ask, 3, 36, sizeof(ask), reply_port, 0, 0, 0, 0 };
	long r = mach_msg_whole(ask_args);
	long result = 0xe00002c7; // kIOReturnUnsupported
	if (r != 0)
		return 0xe00002bc; // kIOReturnError
	if ((ask[0] & 0x80000000u) && ask[6] == 1)
	{
		// the memory, as a fileport, and its size
		uint32_t port = ask[7];
		memcpy(size, &ask[12], 8);
		long fd_args[9] = { port };
		long fd = bsd(431 /* fileport_makefd */, fd_args);
		if (fd >= 0)
		{
			long map_args[9] = { 0, (long) *size, 3, 1 /* MAP_SHARED */, fd, 0 };
			long mapped = bsd(197 /* mmap */, map_args);
			long close_args[9] = { fd };
			bsd(6 /* close */, close_args);
			if (mapped > 0 || mapped < -4095)
			{
				*address = (uint64_t) mapped;
				result = 0;
			}
			else
				result = 0xe00002bd; // kIOReturnNoMemory
		}
		long release[9] = { task_self_name, port };
		mach(18 /* mach_port_deallocate */, release);
	}
	else if (ask[1] >= 36)
		result = (int) ask[8];
	return result;
}

// A surface's Mach port (IOSurfaceCreateMachPort; iokitd/AppleServices.mm, selector 35): iokitd answers a
// word that names the surface ('APOR', the ID below), and the port is made here: a fileport of what iokitd gives for
// it (one end of a socket pair that names the surface, whose last copy closing tells iokitd the port has no senders
// left), which goes to another program in a message as any port does.
static uint32_t surface_port(uint32_t connection, uint32_t reply_port, uint32_t surface)
{
	uint32_t ask[20] = { 0x1513, 36, connection, reply_port, 0, 3100, 0, 1, surface * 4 + 3 };
	long ask_args[9] = { (long) ask, 3, 36, sizeof(ask), reply_port, 0, 0, 0, 0 };
	if (mach_msg_whole(ask_args) != 0 || !(ask[0] & 0x80000000u) || ask[6] != 1)
		return 0;
	return ask[7];
}

// ... and the surface such a port stands for, where a program looks one up (selector 34): the file's second word,
// as the number iokitd takes for a surface's port (0x53000000 | ID). 0: not such a port.
static uint32_t surface_of_port(uint32_t port)
{
	long fd_args[9] = { port };
	long fd = bsd(431 /* fileport_makefd */, fd_args);
	if (fd < 0)
		return 0;
	uint64_t words[2] = { 0, 0 };
	long read_args[9] = { fd, (long) words, sizeof(words), 0 };
	long got = bsd(153 /* pread */, read_args);
	if (got != sizeof(words))
	{
		// (iokitd's ports are sockets since its surfaces are freed: the name waits in the socket, read without taking
		// it, MSG_PEEK | MSG_DONTWAIT, so that every lookup reads it; a file is read as before)
		long peek_args[9] = { fd, (long) words, sizeof(words), 0x2 | 0x80, 0, 0 };
		got = bsd(29 /* recvfrom */, peek_args);
	}
	long close_args[9] = { fd };
	bsd(6 /* close */, close_args);
	if (got != sizeof(words) || words[0] != 0x41535246504f5254ull)
		return 0;
	return 0x53000000u | (uint32_t) words[1];
}

// A word of an answer from iokitd that names memory of the connection where a kernel's answer has an address (the
// GPU's shared regions and queues; iokitd/AppleServices.mm, clientMemoryWord): 0x415056 in its top 24 bits,
// then 16 bits of which memory and 24 of an offset into it. The memory is mapped here once for a connection and the
// word becomes the address.
static struct { uint32_t connection, type; uint64_t address; } client_maps[512];

// The memory of a GPU connection's resources (types from 0x1000 on, by number: iokitd's kMemoryResources), a table for
// each connection. A resource is named once, in the answer that makes it, so none is looked for here; its mapping is
// kept to be undone when the program frees the resource (user_client_trap), as a Mac's kernel does.
#define RESOURCE_MEMORY 0x1000
#define RESOURCE_LIMIT 0x10000
struct resource_memory { uint64_t address, size; };
static struct { uint32_t connection; struct resource_memory* of; } resource_tables[64];
static char resource_tables_lock;

static struct resource_memory* resource_memory(uint32_t connection, uint32_t type, bool make)
{
	struct resource_memory* found = NULL;
	if (type < RESOURCE_MEMORY || type >= RESOURCE_LIMIT)
		return NULL;
	while (__atomic_test_and_set(&resource_tables_lock, __ATOMIC_ACQUIRE))
		;
	for (unsigned i = 0; i < sizeof(resource_tables) / sizeof(resource_tables[0]); i++)
	{
		if (resource_tables[i].of && resource_tables[i].connection == connection)
			found = &resource_tables[i].of[type];
		else if (!resource_tables[i].of && make)
		{
			// (1 MB of addresses; a page of it is memory once written)
			long table = linux_syscall(0, RESOURCE_LIMIT * sizeof(struct resource_memory), 3, 0x4022 /* private, anonymous, no reserve */, -1, 0, 222 /* mmap */);
			if (table < 0 && table > -4096)
				break;
			resource_tables[i].connection = connection;
			resource_tables[i].of = (struct resource_memory*) table;
			found = &resource_tables[i].of[type];
		}
		if (found || !resource_tables[i].of)
			break;
	}
	__atomic_clear(&resource_tables_lock, __ATOMIC_RELEASE);
	return found;
}

static uint64_t client_memory_address(uint32_t connection, uint32_t reply_port, uint32_t type)
{
	if (type >= RESOURCE_MEMORY)
	{
		struct resource_memory made = { 0, 0 };
		long result = client_memory(connection, reply_port, type, &made.address, &made.size);
		if (verbose)
			LOG("applehost[%d]: connection 0x%x, resource %u's memory = 0x%lx: 0x%llx + 0x%llx\n", trace_pid, connection, type - RESOURCE_MEMORY, result,
				(unsigned long long) made.address, (unsigned long long) made.size);
		if (result != 0)
			return 0;
		struct resource_memory* kept = resource_memory(connection, type, true);
		if (kept)
			*kept = made;
		return made.address;
	}
	for (unsigned i = 0; i < sizeof(client_maps) / sizeof(client_maps[0]); i++)
		if (client_maps[i].address && client_maps[i].connection == connection && client_maps[i].type == type)
			return client_maps[i].address;
	uint64_t address = 0, size = 0;
	long result = client_memory(connection, reply_port, type, &address, &size);
	if (verbose)
		LOG("applehost[%d]: connection 0x%x, memory %u = 0x%lx: 0x%llx + 0x%llx\n", trace_pid, connection, type, result, address, size);
	if (result != 0)
		return 0;
	for (unsigned i = 0; i < sizeof(client_maps) / sizeof(client_maps[0]); i++)
		if (!client_maps[i].address)
		{
			client_maps[i].connection = connection;
			client_maps[i].type = type;
			client_maps[i].address = address;
			break;
		}
	return address;
}

static void client_memory_words(uint32_t connection, uint32_t reply_port, char* bytes, uint32_t length)
{
	for (uint32_t at = 0; at + 8 <= length; at += 8)
	{
		uint64_t word;
		memcpy(&word, bytes + at, 8);
		if ((word >> 40) != 0x415056)
			continue;
		uint64_t address = client_memory_address(connection, reply_port, (uint32_t) (word >> 24) & 0xffff);
		word = address ? address + (word & 0xffffff) : 0;
		memcpy(bytes + at, &word, 8);
	}
}

// NECP, the kernel's side of Network.framework's paths (necp_open, necp_client_action: BSD 501 and 502). A program
// opens it, adds a client with what it wants to reach (parameters, as TLVs) and copies back how it would be reached
// (a result, as TLVs: whether a path is satisfied, over which interface). Without it nothing that Network.framework
// carries works, and that is every name lookup: mDNSResponder asks its DNS servers over it, opened it again and
// again, and getaddrinfo never answered. Here there is one answer: a path over the interface Linux's default route
// names (loopback for a loopback address), satisfied for IPv4, with no policies, agents or flows of the kernel's.
// A TLV is a byte of type and four of length, then the value.
//
// The clients: as many as a program makes. Network.framework makes one for every connection and removes few of them
// (on a Mac, 1,207 of the 5,002 it made for 5,000 connections, though every connection was freed), so thousands may be
// there at once, and a Mac holds 20,000 without complaint. (Here there was room for 64 until 2026-12-23: a program's
// 64th connection, and every one after it, was reset.) They are kept 64 to a chunk, mapped when the ones before are
// full; a client's ID says which it is, so none is looked for.
struct necp_client { int fd; uint8_t id[16]; uint16_t length; uint8_t parameters[1024]; };
struct necp_chunk { uint64_t taken, ready; struct necp_client clients[64]; }; // (a bit for each: ready once filled in)
static struct necp_chunk* necp_chunks[1024];
static uint32_t necp_made;

// The client of this ID and descriptor (another descriptor's is not found, as on a Mac), or none.
static struct necp_client* necp_find(int fd, const uint8_t* id, struct necp_chunk** in, uint64_t* bit)
{
	uint16_t slot;
	memcpy(&slot, id + 4, 2);
	struct necp_chunk* chunk = __atomic_load_n(&necp_chunks[slot / 64], __ATOMIC_ACQUIRE);
	*bit = 1ull << (slot % 64);
	*in = chunk;
	if (!chunk || !(__atomic_load_n(&chunk->ready, __ATOMIC_ACQUIRE) & *bit))
		return 0;
	struct necp_client* client = &chunk->clients[slot % 64];
	return client->fd == fd && memcmp(client->id, id, 16) == 0 ? client : 0;
}

// Not ready first, then free: whoever takes it next fills it in unseen. False if another thread was first.
static bool necp_free(struct necp_chunk* chunk, uint64_t bit)
{
	if (!(__atomic_fetch_and(&chunk->ready, ~bit, __ATOMIC_ACQ_REL) & bit))
		return false;
	__atomic_fetch_and(&chunk->taken, ~bit, __ATOMIC_RELEASE);
	return true;
}

static struct necp_client* necp_take(uint16_t* slot, struct necp_chunk** in, uint64_t* bit)
{
	for (int i = 0; i < 1024; i++)
	{
		struct necp_chunk* chunk = __atomic_load_n(&necp_chunks[i], __ATOMIC_ACQUIRE);
		if (!chunk)
		{
			long mapped = linux_syscall(0, sizeof(struct necp_chunk), 3 /* read, write */, 0x22 /* private, anonymous */, -1, 0, 222 /* mmap */);
			if (mapped < 0 && mapped >= -4095)
				return 0;
			if (__atomic_compare_exchange_n(&necp_chunks[i], &chunk, (struct necp_chunk*) mapped, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
				chunk = (struct necp_chunk*) mapped;
			else // (another thread's is there, now in `chunk`)
				linux_syscall(mapped, sizeof(struct necp_chunk), 0, 0, 0, 0, 215 /* munmap */);
		}
		for (uint64_t taken; ~(taken = __atomic_load_n(&chunk->taken, __ATOMIC_RELAXED));)
		{
			int at = __builtin_ctzll(~taken);
			*bit = 1ull << at;
			if (__atomic_fetch_or(&chunk->taken, *bit, __ATOMIC_ACQUIRE) & *bit)
				continue; // (another thread took it first)
			*slot = (uint16_t) (i * 64 + at);
			*in = chunk;
			return &chunk->clients[at];
		}
	}
	return 0;
}

static long necp_open_here(void)
{
	// (a descriptor of its own, which a kqueue can watch and which never becomes readable: nothing here changes)
	long fd = linux_syscall(0, 02000000 /* close on exec */, 0, 0, 0, 0, 19 /* eventfd2 */);
	if (fd < 0)
		return -24; // EMFILE
	// A descriptor's clients go when it is closed. That isn't seen here, but a client of this new descriptor's number
	// can only be of a closed one.
	for (int i = 0; i < 1024; i++)
	{
		struct necp_chunk* chunk = __atomic_load_n(&necp_chunks[i], __ATOMIC_ACQUIRE);
		if (!chunk)
			break;
		for (int at = 0; at < 64; at++)
			if ((__atomic_load_n(&chunk->ready, __ATOMIC_ACQUIRE) & (1ull << at)) && chunk->clients[at].fd == (int) fd)
				necp_free(chunk, 1ull << at);
	}
	return fd;
}

static int necp_interface(uint32_t* index, char name[16], uint32_t* address, uint32_t* netmask, uint32_t* broadcast, uint32_t* mtu, bool loopback)
{
	// the default route's interface, from /proc/net/route (its first line whose destination is 00000000)
	char found[16] = "lo";
	if (!loopback && !*index)
	{
		char text[2048];
		long fd = linux_syscall(-100, (long) "/proc/net/route", 0, 0, 0, 0, 56 /* openat */);
		long n = fd >= 0 ? linux_syscall(fd, (long) text, sizeof(text) - 1, 0, 0, 0, 63 /* read */) : -1;
		if (fd >= 0)
			linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
		text[n > 0 ? n : 0] = 0;
		for (char* line = strchr(text, '\n'); line && line[1]; line = strchr(line + 1, '\n'))
		{
			char* tab = strchr(line + 1, '\t');
			if (tab && strncmp(tab + 1, "00000000\t", 9) == 0 && tab - (line + 1) < 16)
			{
				memcpy(found, line + 1, tab - (line + 1));
				found[tab - (line + 1)] = 0;
				break;
			}
		}
	}
	long s = linux_syscall(2 /* AF_INET */, 2 /* SOCK_DGRAM */, 0, 0, 0, 0, 198 /* socket */);
	if (s < 0)
		return -1;
	struct { char name[16]; union { struct { uint16_t family, port; uint32_t address; } in; int number; char pad[24]; }; } r;
	memset(&r, 0, sizeof(r));
	if (*index)
	{
		r.number = (int) *index;
		if (linux_syscall(s, 0x8910 /* SIOCGIFNAME */, (long) &r, 0, 0, 0, 29 /* ioctl */) < 0)
		{
			linux_syscall(s, 0, 0, 0, 0, 0, 57);
			return -1;
		}
	}
	else
		memcpy(r.name, found, 16);
	memcpy(name, r.name, 16);
	if (linux_syscall(s, 0x8933 /* SIOCGIFINDEX */, (long) &r, 0, 0, 0, 29) == 0)
		*index = (uint32_t) r.number;
	*address = linux_syscall(s, 0x8915 /* SIOCGIFADDR */, (long) &r, 0, 0, 0, 29) == 0 ? r.in.address : 0;
	*netmask = linux_syscall(s, 0x891b /* SIOCGIFNETMASK */, (long) &r, 0, 0, 0, 29) == 0 ? r.in.address : 0;
	*broadcast = linux_syscall(s, 0x8919 /* SIOCGIFBRDADDR */, (long) &r, 0, 0, 0, 29) == 0 ? r.in.address : 0;
	*mtu = linux_syscall(s, 0x8921 /* SIOCGIFMTU */, (long) &r, 0, 0, 0, 29) == 0 ? (uint32_t) r.number : 1500;
	linux_syscall(s, 0, 0, 0, 0, 0, 57 /* close */);
	return *index ? 0 : -1;
}

static size_t necp_tlv(uint8_t* to, size_t at, size_t room, uint8_t type, const void* value, uint32_t length)
{
	if (at + 5 + length > room)
		return at;
	to[at] = type;
	memcpy(to + at + 1, &length, 4);
	memcpy(to + at + 5, value, length);
	return at + 5 + length;
}

static long necp_client_action_here(int fd, uint32_t action, uint8_t* id, size_t id_length, uint8_t* buffer, size_t size)
{
	if (verbose)
		LOG("applehost[%d]: necp_client_action %u on %d (id of %zu bytes, buffer of %zu)\n", trace_pid, action, fd, id_length, size);
	struct necp_chunk* chunk = 0;
	uint64_t bit = 0;
	struct necp_client* client = id && id_length == 16 && action != 1 ? necp_find(fd, id, &chunk, &bit) : 0;
	switch (action)
	{
	case 1: // add: the parameters in, the client's ID out
	{
		uint16_t slot;
		if (!id || id_length != 16 || !buffer || !size || size > sizeof(client->parameters))
			return -22; // EINVAL
		client = necp_take(&slot, &chunk, &bit);
		if (!client)
			return -12; // ENOMEM
		uint32_t n = __sync_add_and_fetch(&necp_made, 1);
		memset(client->id, 0, 16);
		memcpy(client->id, "AGSM", 4);
		memcpy(client->id + 4, &slot, 2);
		client->id[6] = 0x40, client->id[8] = 0x80; // (a UUID of version 4, as far as its bits say)
		uint32_t pid = (uint32_t) linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */);
		memcpy(client->id + 9, &pid, 3);
		memcpy(client->id + 12, &n, 4);
		client->fd = fd;
		client->length = (uint16_t) size;
		memcpy(client->parameters, buffer, size);
		memcpy(id, client->id, 16);
		__atomic_fetch_or(&chunk->ready, bit, __ATOMIC_RELEASE);
		return 0;
	}
	case 2: // remove
		return client && necp_free(chunk, bit) ? 0 : -2; // ENOENT
	case 3: // copy the parameters
		if (!client)
			return -2;
		if (size < client->length)
			return -22;
		memcpy(buffer, client->parameters, client->length);
		return client->length;
	case 4: // copy the result
	{
		if (!client || !buffer)
			return -2;
		// where to: the remote address among the parameters, if there is one (type 13, a prefix's byte then a sockaddr)
		bool loopback = false, six = false;
		const uint8_t* p = client->parameters;
		for (size_t at = 0; at + 5 <= client->length;)
		{
			uint32_t length;
			memcpy(&length, p + at + 1, 4);
			if (at + 5 + length > client->length)
				break;
			if (p[at] == 13 && length >= 1 + 8)
			{
				const uint8_t* sa = p + at + 5 + 1;
				if (sa[1] == 2 /* AF_INET */ && sa[4] == 127)
					loopback = true;
				if (sa[1] == 30 /* AF_INET6 */ && length >= 1 + 24)
				{
					static const uint8_t one[16] = { [15] = 1 };
					six = true;
					loopback = memcmp(sa + 8, one, 16) == 0;
				}
			}
			at += 5 + length;
		}
		uint32_t index = 0, address, netmask, broadcast, mtu;
		char name[16];
		bool there = necp_interface(&index, name, &address, &netmask, &broadcast, &mtu, loopback) == 0;
		bool satisfied = there && (loopback || !six); // (no IPv6 route out of a container here)
		size_t at = 0;
		at = necp_tlv(buffer, at, size, 1 /* the client's ID */, client->id, 16);
		uint32_t policy = 1; // pass
		at = necp_tlv(buffer, at, size, 2 /* the policy's result */, &policy, 4);
		uint32_t flags = (satisfied ? 0x20 : 0) | 0x04 /* has IPv4 */ | (loopback ? 0x01 | 0x08 : 0);
		at = necp_tlv(buffer, at, size, 7 /* flags */, &flags, 4);
		if (satisfied)
		{
			at = necp_tlv(buffer, at, size, 5 /* the interface's index */, &index, 4);
			at = necp_tlv(buffer, at, size, 10 /* the effective MTU */, &mtu, 4);
		}
		return (long) at;
	}
	case 9: // copy an interface, by its index
	{
		uint32_t index = 0, address, netmask, broadcast, mtu;
		char name[16];
		if (!id || id_length != 4 || !buffer || size < 100)
			return -22;
		memcpy(&index, id, 4);
		if (!index || necp_interface(&index, name, &address, &netmask, &broadcast, &mtu, false) != 0)
			return -6; // ENXIO
		memset(buffer, 0, size);
		// struct necp_interface_details: the name (24 bytes), then index, generation, functional type, delegate,
		// flags and MTU, two signatures (21 bytes each), and at 92 the IPv4 netmask and broadcast address
		bool loop = strcmp(name, "lo") == 0;
		memcpy(buffer, name, 16);
		uint32_t words[6] = { index, 1, loop ? 1 /* loopback */ : 2 /* wired */, 0,
			0x0080 /* has a netmask */ | (loop ? 0 : 0x0100 | 0x0200 | 0x0400 /* broadcast, multicast, DNS */) | 0x1000 /* IPv4 routable */, mtu };
		memcpy(buffer + 24, words, sizeof(words));
		memcpy(buffer + 92, &netmask, 4);
		memcpy(buffer + 96, &broadcast, 4);
		return 0;
	}
	case 17: // add a flow: {agent's UUID, the flow's registration ID, u16 flags, u16 how many statistics}; the ID out
	{
		// (What Network.framework asks before it opens a connection's socket, URLSession's among them: without it
		// every such connection ended "No such file or directory". There is no nexus to give a flow here, so the
		// framework goes on to a socket of its own, as it does on a Mac for a path without one.)
		if (!client)
			return -2;
		if (!buffer || size < 36)
			return -22;
		uint32_t n = __sync_add_and_fetch(&necp_made, 1);
		memcpy(buffer + 16, client->id, 12);
		buffer[16] = 'F';
		memcpy(buffer + 28, &n, 4);
		return 0;
	}
	case 18: // remove a flow: 0, whether or not there is one, as on a Mac
		return 0;
	case 16: // copy a client's result that has changed: none has
	case 15:
		return -2; // ENOENT
	case 13: // map the sysctls the kernel shares: none
	case 10: // statistics, the route cache: taken, kept nowhere
	case 14:
		return action == 13 ? -45 /* ENOTSUP */ : 0;
	default:
		return -2;
	}
}

// Buffers of the GPU's that are the program's own memory (Metal's newBufferWithBytesNoCopy; the plugin asks for a
// resource of kind 1 with the memory's address at +0x38 and its length at +0x48). A kernel pins the pages; iokitd
// has memory of its own for every resource, which the host draws from. So what the program's pages hold is copied
// into iokitd's: when the buffer is made, and before every submission of commands on the connection (trap 0).
// WindowServer makes such buffers over the pictures and the text other programs share with it; drawn from
// iokitd's empty memory, they were nothing. (Read through the kernel: the program may have unmapped the pages.)
// Only what the program has changed since the last time is copied: iokitd's memory is also where the GPU's host
// leaves what it draws into a texture over such a buffer (SwiftUI's renderer keeps the distance field and the masks
// of an icon in one, and never writes them itself), and on a Mac those are the same pages. Copied whole before every
// submission, the program's untouched zeros went over what the GPU had drawn a command buffer earlier, and an app
// icon lost its highlights and its shadow. `seen` is what the program's pages held when last looked at.
static struct { uint32_t connection; uint64_t from, to, length, seen; } own_buffers[512];
static uint32_t own_buffers_lock; // (held while they are copied: a thread may free one, its memory with it, meanwhile)

static void own_buffers_hold(void)
{
	while (__atomic_exchange_n(&own_buffers_lock, 1, __ATOMIC_ACQUIRE))
		linux_syscall(0, 0, 0, 0, 0, 0, 124 /* sched_yield */);
}

static void own_buffers_let_go(void)
{
	__atomic_store_n(&own_buffers_lock, 0, __ATOMIC_RELEASE);
}

static void own_buffer_forget(int i)
{
	if (own_buffers[i].seen)
		linux_syscall((long) own_buffers[i].seen, (long) own_buffers[i].length, 0, 0, 0, 0, 215 /* munmap */);
	own_buffers[i].seen = 0;
	own_buffers[i].length = 0;
}

// The words of `now` that are not what was `seen` go to `to`, and are what is seen from now on. (By the word, not by the
// page: the same page holds what the GPU has written and nobody has copied back yet, and the program's older bytes for
// it went over that. CoreAnimation keeps a frame's small buffers one after another in one of 256 KB, the GPU's answers
// among what the program writes for the next frame.)
static void own_buffer_words(const uint8_t* now, uint8_t* seen, uint8_t* to, uint64_t length)
{
	uint64_t at = 0;
	for (; at + 4 <= length; at += 4)
	{
		uint32_t word;
		memcpy(&word, now + at, 4);
		if (word != *(const uint32_t*) (seen + at))
			*(uint32_t*) (to + at) = *(uint32_t*) (seen + at) = word;
	}
	for (; at < length; at++)
		if (now[at] != seen[at])
			to[at] = seen[at] = now[at];
}

// (with the lock held)
static void own_buffers_sync_held(uint32_t connection, int only)
{
	enum { kPiece = 0x40000, kPage = 0x4000 };
	long mem = -1;
	uint8_t* piece = 0;
	for (int i = only >= 0 ? only : 0; i < (int) (sizeof(own_buffers) / sizeof(own_buffers[0])); i++)
	{
		if (own_buffers[i].length && own_buffers[i].connection == connection)
		{
			if (mem < 0)
				mem = linux_syscall(-100, (long) "/proc/self/mem", 0x80000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
			if (!piece)
			{
				long mapped = linux_syscall(0, kPiece, 3 /* read, write */, 0x22 /* private, anonymous */, -1, 0, 222 /* mmap */);
				piece = mapped > 0 || mapped < -4095 ? (uint8_t*) mapped : 0;
			}
			if (!own_buffers[i].seen)
			{
				long mapped = linux_syscall(0, (long) own_buffers[i].length, 3, 0x22, -1, 0, 222 /* mmap */);
				own_buffers[i].seen = mapped > 0 || mapped < -4095 ? (uint64_t) mapped : 0;
			}
			uint8_t* seen = (uint8_t*) own_buffers[i].seen;
			uint8_t* to = (uint8_t*) own_buffers[i].to;
			int gone = mem < 0 || !piece || !seen;
			for (uint64_t at = 0; !gone && at < own_buffers[i].length; at += kPiece)
			{
				uint64_t n = own_buffers[i].length - at < kPiece ? own_buffers[i].length - at : kPiece;
				if (linux_syscall(mem, (long) piece, (long) n, (long) (own_buffers[i].from + at), 0, 0, 67 /* pread64 */) != (long) n)
				{
					gone = 1;
					break;
				}
				for (uint64_t page = 0; page < n; page += kPage)
				{
					uint64_t m = n - page < kPage ? n - page : kPage;
					if (memcmp(piece + page, seen + at + page, m) != 0)
						own_buffer_words(piece + page, seen + at + page, to + at + page, m);
				}
			}
			if (gone)
				own_buffer_forget(i); // (gone: the memory, or what it was copied to)
		}
		if (only >= 0)
			break;
	}
	if (piece)
		linux_syscall((long) piece, kPiece, 0, 0, 0, 0, 215 /* munmap */);
	if (mem >= 0)
		linux_syscall(mem, 0, 0, 0, 0, 0, 57 /* close */);
}

static void own_buffers_sync(uint32_t connection)
{
	own_buffers_hold();
	own_buffers_sync_held(connection, -1);
	own_buffers_let_go();
}

// ... and the other way, once a submission's commands are done: what the GPU wrote into such a buffer (a copy from a
// texture, a compute kernel's output) is in iokitd's memory, and the program reads its own pages. Whatever differs
// there from what was last seen is the GPU's, and goes to the program's pages. CoreSimulator's render server makes
// every buffer of a simulated device over memory it shares with the device's process: a texture copied to a buffer
// there read zeros, and the simulator's icon service, which draws an icon and copies it out to look at, found "a
// fully transparent image" and showed its placeholder.
// (Only the words the GPU changed, for the same reason: the program goes on writing the rest of the page meanwhile.)
// (One write for each run of them, through /proc/self/mem as the reads are: the program may have unmapped the pages.
// process_vm_writev, which takes many at once, is not in every kernel: the containers' usual one is built without it
// (CONFIG_CROSS_MEMORY_ATTACH), and there nothing at all was copied back.)
static void own_buffers_back(uint32_t connection)
{
	enum { kPage = 0x4000 };
	long mem = -1;
	own_buffers_hold();
	for (int i = 0; i < (int) (sizeof(own_buffers) / sizeof(own_buffers[0])); i++)
	{
		if (!own_buffers[i].length || own_buffers[i].connection != connection || !own_buffers[i].seen)
			continue;
		uint8_t* seen = (uint8_t*) own_buffers[i].seen;
		const uint8_t* host = (const uint8_t*) own_buffers[i].to;
		uint64_t length = own_buffers[i].length;
		int gone = 0;
		for (uint64_t page = 0; !gone && page < length; page += kPage)
		{
			uint64_t end = length - page < kPage ? length : page + kPage;
			if (memcmp(host + page, seen + page, end - page) == 0)
				continue;
			for (uint64_t at = page; !gone && at < end; )
			{
				// (a run goes to `seen` first and is copied from there: the host's memory may change again meanwhile, and what
				// was not written must not be taken for seen)
				uint64_t first = at;
				while (at < end)
				{
					uint64_t step = end - at < 4 ? end - at : 4;
					uint8_t word[4];
					memcpy(word, host + at, step);
					if (memcmp(word, seen + at, step) == 0)
						break;
					memcpy(seen + at, word, step);
					at += step;
				}
				if (at == first)
				{
					at += 4;
					continue;
				}
				if (mem < 0)
					mem = linux_syscall(-100, (long) "/proc/self/mem", 0x80002 /* read and write, O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
				if (mem < 0 || linux_syscall(mem, (long) (seen + first), (long) (at - first), (long) (own_buffers[i].from + first), 0, 0, 68 /* pwrite64 */)
					!= (long) (at - first))
					gone = 1;
			}
		}
	}
	own_buffers_let_go();
	if (mem >= 0)
		linux_syscall(mem, 0, 0, 0, 0, 0, 57 /* close */);
}

// While the program's buffers are kept in step by copying, nobody may hear that a submission is done before its results
// are copied back: iokitd tells the program's notification queue itself, and the thread that waits there read the old
// bytes when it was quicker than the one that submitted (about 1 in 100 of the brightness values CoreAnimation has the
// GPU take under the simulator's status bar: its clock stayed white on white). So iokitd is asked to hold what it has to
// say of this submission, by a number of ours in the method's selector, and to say it afterwards (AppleServices.mm,
// kHoldDone and kSayDone).
#define HOLD_DONE 0x40000000u
#define SAY_DONE 0x80000000u
static uint32_t own_buffers_submissions;

// (the number to submit with, or 0 when the connection has no such buffers)
static uint32_t own_buffers_submission(uint32_t connection)
{
	bool any = false;
	own_buffers_hold();
	for (int i = 0; !any && i < (int) (sizeof(own_buffers) / sizeof(own_buffers[0])); i++)
		any = own_buffers[i].length && own_buffers[i].connection == connection;
	own_buffers_let_go();
	if (!any)
		return 0;
	uint32_t number;
	do
		number = __atomic_add_fetch(&own_buffers_submissions, 1, __ATOMIC_RELAXED) & 0x3fffff;
	while (!number);
	return number;
}

static void own_buffers_say_done(uint32_t connection, uint32_t number)
{
	long none[9] = { 0 };
	uint32_t reply_port = (uint32_t) mach(26 /* mach_reply_port */, none);
	uint32_t message[64];
	memset(message, 0, sizeof(message));
	message[0] = 0x1513;
	message[1] = 84;
	message[2] = connection;
	message[3] = reply_port;
	message[5] = 2865; // io_connect_method
	message[7] = 1;
	message[8] = SAY_DONE | number << 8;
	// (no scalars, no bytes and nothing out of line in, and none asked for)
	long send[9] = { (long) message, 3, 84, sizeof(message), reply_port, 0, 0, 0, 0 };
	mach_msg_whole(send);
	long drop[9] = { task_self_name, reply_port, 1 /* the receive right */, -1 };
	mach(19 /* mach_port_mod_refs */, drop);
}

static void own_buffer_made(uint32_t connection, uint64_t from, uint64_t to, uint64_t length)
{
	int slot = -1;
	own_buffers_hold();
	for (int i = 0; i < (int) (sizeof(own_buffers) / sizeof(own_buffers[0])); i++)
	{
		// (the same pages again: the buffer that was over them is gone)
		if (own_buffers[i].length && own_buffers[i].connection == connection && own_buffers[i].from == from)
			own_buffer_forget(i);
		if (slot < 0 && !own_buffers[i].length)
			slot = i;
	}
	if (slot >= 0)
	{
		own_buffers[slot].connection = connection;
		own_buffers[slot].from = from;
		own_buffers[slot].to = to;
		own_buffers[slot].length = length;
		own_buffers[slot].seen = 0;
		own_buffers_sync_held(connection, slot);
	}
	own_buffers_let_go();
	if (slot < 0)
		return;
	if (verbose)
		LOG("applehost[%d]: a GPU buffer over the program's memory at 0x%llx, 0x%llx bytes, is kept in step at 0x%llx\n", trace_pid,
			(unsigned long long) from, (unsigned long long) length, (unsigned long long) to);
}

// iokit_user_client_trap (IOConnectTrap0 to 6): a call into the kernel's driver with six words, some of them
// addresses the driver reads and writes. iokitd gets it as a method of the connection, 0x10000 + the trap's index,
// with the six words and this process's Linux ID (it reads what they point to itself); its answer's first scalar is
// what the trap returns, and its bytes are records of what to write where an argument points: the argument's
// index, a length, the bytes (padded to 8), client memory words in them made addresses.
#define MACH_TRAP_iokit_user_client 100
static long user_client_trap(long* a)
{
	uint32_t connection = (uint32_t) a[0], index = (uint32_t) a[1];
	uint32_t submission = index == 0 ? own_buffers_submission(connection) : 0;
	if (submission)
		own_buffers_sync(connection);
	// (IOSurfaceClientRelease: the client is gone, and its memory with it, below. Forgotten before iokitd hears of it,
	// which may give the number to another surface.)
	struct surface_memory released = {};
	if (index == 4 && connection == surface_connection && a[2])
		surface_open((uint32_t) a[2], -1, &released);
	// (a resource of the GPU's is freed, by its number: the same)
	struct resource_memory* resource = index == 1 && a[2] > 0 && a[2] < RESOURCE_LIMIT ? resource_memory(connection, RESOURCE_MEMORY + (uint32_t) a[2], false) : NULL;
	if (resource && resource->address)
	{
		released.address[0] = resource->address;
		released.size[0] = resource->size;
		resource->address = 0;
		own_buffers_hold();
		for (int i = 0; i < (int) (sizeof(own_buffers) / sizeof(own_buffers[0])); i++)
			if (own_buffers[i].length && own_buffers[i].connection == connection && own_buffers[i].to == released.address[0])
				own_buffer_forget(i);
		own_buffers_let_go();
	}
	long none[9] = { 0 };
	uint32_t reply_port = (uint32_t) mach(26 /* mach_reply_port */, none);
	uint32_t message[1200];
	memset(message, 0, 160);
	message[0] = 0x1513;
	message[2] = connection;
	message[3] = reply_port;
	message[5] = 2865; // io_connect_method
	message[7] = 1;    // (the data representation: little-endian)
	message[8] = submission ? HOLD_DONE | submission << 8 : 0x10000 + index;
	message[9] = 7;
	uint64_t scalars[7] = { (uint64_t) a[2], (uint64_t) a[3], (uint64_t) a[4], (uint64_t) a[5], (uint64_t) a[6], (uint64_t) a[7],
		(uint64_t) linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */) };
	memcpy(&message[10], scalars, sizeof(scalars));
	// (the bytes in: for trap 0 of the GPU's connection, command buffers submitted, what its third argument points
	// to, as long as the second says; none otherwise. Nothing out of line; room for 4096 bytes and 16 scalars out.)
	uint32_t bytes = index == 0 && a[4] && (uint64_t) a[3] > 0 && (uint64_t) a[3] <= 2048 ? (uint32_t) a[3] : 0;
	uint32_t padded = (bytes + 3) & ~3u;
	message[24] = bytes;
	if (bytes)
	{
		// (read through the kernel: another connection's trap 0 takes two numbers, IOSurface's a surface and a
		// category, and what the next register holds then is nothing to read from)
		long mem = linux_syscall(-100, (long) "/proc/self/mem", 0x80000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
		long got = mem >= 0 ? linux_syscall(mem, (long) &message[25], bytes, (long) a[4], 0, 0, 67 /* pread64 */) : -1;
		if (mem >= 0)
			linux_syscall(mem, 0, 0, 0, 0, 0, 57 /* close */);
		if (got != (long) bytes)
		{
			bytes = padded = 0;
			message[24] = 0;
		}
	}
	uint32_t* rest = &message[25 + padded / 4];
	memset(rest, 0, 40);
	rest[4] = 4096;
	rest[5] = 16;
	message[1] = 140 + padded;
	long send[9] = { (long) message, 3, 140 + padded, sizeof(message), reply_port, 0, 0, 0, 0 };
	long r = mach_msg_whole(send);
	long result = 0xe00002bc; // kIOReturnError
	if (r == 0 && message[5] == 2965)
	{
		result = (int) message[8];
		if (result == 0 && message[1] >= 44)
		{
			uint32_t length = message[9];
			char* bytes = (char*) &message[10];
			const uint32_t* after = (const uint32_t*) (bytes + ((length + 3) & ~3u));
			uint64_t returned = 0;
			if (after[0] >= 1)
				memcpy(&returned, after + 1, 8);
			result = (long) returned;
			for (uint32_t at = 0; at + 8 <= length; )
			{
				uint32_t argument, size;
				memcpy(&argument, bytes + at, 4);
				memcpy(&size, bytes + at + 4, 4);
				if (argument >= 6 || at + 8 + size > length)
					break;
				client_memory_words(connection, reply_port, bytes + at + 8, size);
				if (a[2 + argument])
					memcpy((void*) a[2 + argument], bytes + at + 8, size);
				at += 8 + ((size + 7) & ~7u);
			}
		}
	}
	long drop[9] = { task_self_name, reply_port, 1 /* the receive right */, -1 };
	mach(19 /* mach_port_mod_refs */, drop);
	for (int k = 0; k < 3; k++)
	{
		long unmap[9] = { (long) released.address[k], (long) released.size[k] };
		if (released.address[k])
			bsd(73 /* munmap */, unmap);
	}
	if (verbose)
		LOG("applehost[%d]: user client trap %u on 0x%x (%lx, %lx, %lx, %lx) = 0x%lx\n", trace_pid, index, connection, a[2], a[3], a[4], a[5], result);
	if (submission)
	{
		own_buffers_back(connection);
		own_buffers_say_done(connection, submission);
	}
	return result;
}

// The surfaces this process has open (an IOSurfaceClient of the framework's for each), by ID. A kernel answers a
// lookup of one the task already has with -1 where the record's first address would be, and IOSurface.framework then
// takes its own record of the surface from its cache (IOSurfaceClientLookupFromMachPort). Given a whole record
// again it made a second client for the surface and put that in the cache in place of the first, which others still
// held: the simulator's render server, handed a surface by port that it had already, later used a client that had
// been freed. A surface is open from its create or first lookup to the release of its client (trap 4). A kernel then
// takes the surface's memory out of the task, so what was mapped here for it is kept with it, and unmapped then: left
// mapped, the simulator's render server and its Metal host held every screen-sized surface they had ever been given.
static uint32_t open_surfaces[4096];
static struct surface_memory open_surfaces_memory[4096];
static char open_surfaces_lock;

// Whether the surface is open; with change 1 it is from now on, with this memory, and with -1 no longer (its memory is
// answered).
static bool surface_open(uint32_t surface, int change, struct surface_memory* memory)
{
	while (__atomic_test_and_set(&open_surfaces_lock, __ATOMIC_ACQUIRE))
		;
	bool found = false;
	int free_slot = -1;
	for (unsigned i = 0; i < sizeof(open_surfaces) / sizeof(open_surfaces[0]); i++)
	{
		if (open_surfaces[i] == surface)
		{
			found = true;
			if (change < 0)
			{
				open_surfaces[i] = 0;
				*memory = open_surfaces_memory[i];
			}
			break;
		}
		if (!open_surfaces[i] && free_slot < 0)
			free_slot = (int) i;
	}
	if (!found && change > 0 && free_slot >= 0)
	{
		open_surfaces[free_slot] = surface;
		open_surfaces_memory[free_slot] = *memory;
	}
	__atomic_clear(&open_surfaces_lock, __ATOMIC_RELEASE);
	return found;
}

static long mach_msg2(long* a)
{
	uint64_t data = a[0], options = a[1];
	uint32_t bits = (uint32_t) a[2], send_size = (uint32_t) ((uint64_t) a[2] >> 32);
	uint32_t remote = (uint32_t) a[3], local = (uint32_t) ((uint64_t) a[3] >> 32);
	uint32_t voucher = (uint32_t) a[4], id = (uint32_t) ((uint64_t) a[4] >> 32);
	uint32_t rcv_name = (uint32_t) ((uint64_t) a[5] >> 32);
	uint32_t rcv_size = (uint32_t) a[6], priority = (uint32_t) ((uint64_t) a[6] >> 32);
	uint64_t timeout = a[7], rcv_addr = 0;
	if (options & MACH64_MSG_VECTOR)
	{
		// the message and where to receive, apart (its second element, auxiliary data, has no place in the old trap)
		const struct mach_msg_vector* v = (const struct mach_msg_vector*) data;
		data = v[0].data;
		rcv_addr = v[0].rcv_addr;
		if (v[0].rcv_size)
			rcv_size = v[0].rcv_size;
		// (with a vector the register holds how many elements it has, not the message's size)
		send_size = v[0].send_size;
	}
	if ((options & MACH64_SEND_MSG) && data)
	{
		uint32_t* header = (uint32_t*) data;
		header[0] = bits;
		header[1] = send_size;
		header[2] = remote;
		header[3] = local;
		header[4] = voucher;
		header[5] = id;
	}
	if ((options & 3) == 3 && !(options & MACH64_MSG_VECTOR) && data && mach_vm_map_request((uint32_t*) data, id, remote, local, send_size))
		return 0;
	// io_connect_map_memory_into_task (IOConnectMapMemory): iokitd is a process, not a kernel, and cannot map into
	// this one. It lends the memory as a file instead, which is mapped here (client_memory); the answer is put
	// together as the kernel's would be.
	if ((options & 3) == 3 && !(options & MACH64_MSG_VECTOR) && data && id == 2863 && send_size == 72)
	{
		uint32_t* message = (uint32_t*) data;
		uint32_t memory_type = message[12];
		uint64_t address = 0, size = 0;
		long result = client_memory(remote, local, memory_type, &address, &size);
		if (verbose)
			LOG("applehost[%d]: IOConnectMapMemory type %u = 0x%lx: 0x%llx + 0x%llx\n", trace_pid, memory_type, result, address, size);
		message[0] = 0x1200;
		message[1] = result == 0 ? 52 : 36;
		message[2] = 0;
		message[3] = local;
		message[4] = 0;
		message[5] = 2963;
		message[6] = 0;
		message[7] = 1;
		message[8] = (uint32_t) result;
		memcpy(&message[9], &address, 8);
		memcpy(&message[11], &size, 8);
		return 0;
	}
	// Requests whose form changed since the XNU that darlingserver holds: sent in the form it knows
	if ((options & 3) == 3 && !(options & MACH64_MSG_VECTOR) && data && id == 3403 && send_size == 64 && ((const uint32_t*) data)[6] == 3)
	{
		// mach_ports_register: three port descriptors now; an out-of-line array of ports and its count then
		uint32_t* message = (uint32_t*) data;
		uint32_t ports[3] = { message[7], message[10], message[13] };
		uint32_t old[40] = { bits, 56, remote, local, voucher, id, 1 };
		uint64_t array = (uint64_t) ports;
		memcpy(&old[7], &array, 8);
		old[9] = (2u << 24) | ((message[9] >> 16 & 0xff) << 16); // an array of ports, of the rights the descriptors named
		old[10] = 3;
		old[11] = 0;
		old[12] = 1; // the NDR record
		old[13] = 3;
		long old_args[9] = { (long) old, (long) (uint32_t) options, 56, sizeof(old), rcv_name, (long) timeout, priority, 0, 0 };
		long r = mach_msg_whole(old_args);
		if (r == 0)
			memcpy(message, old, old[1] < rcv_size ? old[1] : rcv_size);
		if (verbose)
			LOG("applehost: mach_msg2: mach_ports_register (0x%x, 0x%x, 0x%x) = %ld, %d\n", ports[0], ports[1], ports[2], r, (int) old[8]);
		return r;
	}
	if ((options & 3) == 3 && !(options & MACH64_MSG_VECTOR) && data && id == 3404)
	{
		// mach_ports_lookup: the answer is three port descriptors now; an out-of-line array of ports then
		uint32_t* message = (uint32_t*) data;
		uint32_t old[64];
		memcpy(old, message, send_size < sizeof(old) ? send_size : sizeof(old));
		long old_args[9] = { (long) old, (long) (uint32_t) options, send_size, sizeof(old), rcv_name, (long) timeout, priority, 0, 0 };
		long r = mach_msg_whole(old_args);
		if (r != 0)
			return r;
		if (!(old[0] & 0x80000000u) || old[6] != 1)
		{
			// an error: as it is
			memcpy(message, old, old[1] < rcv_size ? old[1] : rcv_size);
			return 0;
		}
		uint64_t array;
		memcpy(&array, &old[7], 8);
		uint32_t count = old[10], ports[3] = { 0, 0, 0 };
		for (uint32_t i = 0; i < count && i < 3 && array; i++)
			ports[i] = ((const uint32_t*) array)[i];
		if (array && count)
		{
			long deallocate[9] = { task_self_name, (long) (array & ~(HOST_PAGE - 1)), (long) HOST_PAGE };
			mach(MACH_TRAP_vm_deallocate, deallocate);
		}
		message[0] = old[0];
		message[1] = 64;
		message[2] = old[2];
		message[3] = old[3];
		message[4] = old[4];
		message[5] = old[5];
		message[6] = 3;
		for (int i = 0; i < 3; i++)
		{
			message[7 + i * 3] = ports[i];
			message[8 + i * 3] = 0;
			message[9 + i * 3] = 17u << 16; // a send right, in a port descriptor
		}
		if (verbose && !trace_terse)
			LOG("applehost: mach_msg2: mach_ports_lookup = 0x%x, 0x%x, 0x%x\n", ports[0], ports[1], ports[2]);
		return 0;
	}
	// A receive that waits in step with a sender (MACH_RCV_SYNC_WAIT, a reply to a synchronous XPC message): the port
	// it is in step with travels where a sent message's destination does; the old trap takes it as its "notify" port.
	if ((options & 0x4000) && !(options & MACH64_SEND_MSG))
		priority = remote;
	long args[9] = { (long) data, (long) (uint32_t) options, send_size, rcv_size, rcv_name, (long) timeout, priority, (long) rcv_addr, 0 };
	if (verbose && !trace_terse)
		LOG("applehost: mach_msg2: options 0x%llx, id %u to 0x%x (reply to 0x%x), %u bytes, receive %u bytes on 0x%x\n", options, id,
			remote, local, send_size, rcv_size, rcv_name);
	if (verbose && !trace_terse && (options & MACH64_SEND_MSG) && send_size >= 44)
	{
		const uint32_t* q = (const uint32_t*) data;
		LOG("applehost: mach_msg2: sent %x %x %x %x %x %x %x %x %x %x %x %x %x %x\n", q[6], q[7], q[8], q[9], q[10], q[11], q[12], q[13],
			q[14], q[15], q[16], q[17], q[18], q[19]);
	}
	if (verbose && !trace_terse && (options & MACH64_SEND_MSG) && send_size > 28 && id >= 0x10000000)
	{
		// an XPC message: its text (the keys and names in it)
		char text[400];
		uint32_t n = send_size - 24 < sizeof(text) - 1 ? send_size - 24 : sizeof(text) - 1;
		for (uint32_t i = 0; i < n; i++)
		{
			char c = ((const char*) data)[24 + i];
			text[i] = c >= 32 && c < 127 ? c : '.';
		}
		text[n] = 0;
		LOG("applehost: mach_msg2: xpc: %s\n", text);
	}
	bool request = (options & 3) == 3 && data && send_size >= 24 && id < 0x10000000;
	uint32_t request_flavor = request && send_size >= 40 ? ((const uint32_t*) data)[9] : 0;
	if (request && id == 2865 && send_size >= 48 && ((const uint32_t*) data)[8] == 34 && ((const uint32_t*) data)[9] >= 1)
	{
		// (IOSurfaceLookupFromMachPort: the port, a scalar, becomes the surface it stands for)
		uint64_t* scalar = (uint64_t*) ((char*) data + 40);
		uint32_t surface = surface_of_port((uint32_t) *scalar);
		if (verbose)
			LOG("applehost[%d]: a surface is looked up by its port 0x%llx: %s 0x%x\n", trace_pid, (unsigned long long) *scalar, surface ? "surface" : "not one of ours", surface);
		if (surface)
			*scalar = surface;
	}
	uint32_t method_selector = request && id == 2865 && send_size >= 40 ? ((const uint32_t*) data)[8] : ~0u;
	uint64_t own_from = 0, own_length = 0;
	if (request && id == 2865 && send_size >= 44 + 0x70 && ((const uint32_t*) data)[8] == 9 && ((const uint32_t*) data)[9] == 0
		&& ((const uint32_t*) data)[10] >= 0x70)
	{
		// (a resource of the GPU's is asked for: a buffer over the program's own memory? See own_buffers.)
		const char* asked = (const char*) data + 44;
		uint32_t kind;
		memcpy(&kind, asked + 0x58, 4);
		if (kind == 1)
		{
			memcpy(&own_from, asked + 0x38, 8);
			memcpy(&own_length, asked + 0x48, 8);
		}
	}
	uint64_t mapped_size = 0;
	if (request && id == 4811 && send_size >= 100 && verbose)
		memcpy(&mapped_size, (const uint32_t*) data + 14, 8);
	// (command buffers submitted several at once come as a method, 29, not as the trap: the buffers over the
	// program's memory are brought in step around it the same, see own_buffers)
	uint32_t submission = method_selector == 29 ? own_buffers_submission(remote) : 0;
	if (submission)
	{
		own_buffers_sync(remote);
		((uint32_t*) data)[8] = HOLD_DONE | submission << 8 | 29;
	}
	// (those whose answers are changed below)
	bool whole = request && (id == 2865 || id == 3240 || id == 3242);
	long ret = whole ? mach_msg_whole(args) : mach(MACH_TRAP_mach_msg_overwrite, args);
	if (submission)
	{
		// (the program's message as it was, unless the answer is there now: it may send the same one again)
		if (((uint32_t*) data)[8] == (HOLD_DONE | submission << 8 | 29))
			((uint32_t*) data)[8] = 29;
		own_buffers_back(remote);
		own_buffers_say_done(remote, submission);
	}
	if (request && ret == 0 && id == 4811 && mapped_size && verbose)
	{
		// (tracing: memory of an object mapped here, another program's shared with this one as a rule: where,
		// how much, and how much of it is not zero, by a byte in every 64, of at most the first megabyte)
		const uint32_t* r = (const uint32_t*) (rcv_addr ? rcv_addr : data);
		if (r[5] == 4911 && r[8] == 0)
		{
			uint64_t address;
			memcpy(&address, &r[9], 8);
			uint64_t look = mapped_size < 0x100000 ? mapped_size : 0x100000, set = 0;
			static char page[4096];
			for (uint64_t at = 0; at < look; at += 4096)
			{
				// (read through the kernel, which answers an error where the pages cannot be read)
				long got = linux_syscall(-100, (long) "/proc/self/mem", 0x80000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
				if (got < 0)
					break;
				long n = linux_syscall(got, (long) page, sizeof(page), (long) (address + at), 0, 0, 67 /* pread64 */);
				linux_syscall(got, 0, 0, 0, 0, 0, 57 /* close */);
				if (n != (long) sizeof(page))
					break;
				for (unsigned k = 0; k < sizeof(page); k += 64)
					set += page[k] != 0 || page[k + 1] != 0 || page[k + 2] != 0 || page[k + 3] != 0;
			}
			LOG("applehost[%d]: an object's memory is mapped at 0x%llx, 0x%llx bytes: %llu of %llu sampled words set\n", trace_pid,
				(unsigned long long) address, (unsigned long long) mapped_size, (unsigned long long) set, (unsigned long long) (look / 64));
		}
	}
	if (request && ret == 0)
	{
		// A routine that darlingserver's XNU does not have (MIG_BAD_ID)
		uint32_t* r = (uint32_t*) (rcv_addr ? rcv_addr : data);
		if (r[1] == 36 && r[8] == (uint32_t) -303)
		{
			// mach_port_assert_attributes (a port's guard is as libxpc expects, or the caller dies): it is
			bool asserted = id == 3242 && request_flavor == 8;
			// mach_port_is_connection_for_service (libxpc, of a connection that arrives at a listener: is its port
			// one made for this service? If not, the connection is dropped): it is, under no filter policy
			static int no_3240 = -1;
			if (no_3240 < 0)
				no_3240 = access("/private/var/db/applehost-no-3240", F_OK) == 0;
			bool connection = id == 3240 && rcv_size >= 44 && !no_3240;
			if (verbose && !(trace_terse && (asserted || connection)))
				LOG("applehost[%d]: MIG routine %u is not there%s\n", trace_pid, id, asserted || connection ? ": answered as held" : "");
			if (asserted)
				r[8] = 0;
			if (connection)
			{
				r[1] = 44;
				r[8] = 0;
				r[9] = r[10] = 0;
			}
		}
	}
	if (request && ret == 0 && id == 2865)
	{
		// An IOSurface record from iokitd (a create or a lookup's answer to IOConnectCallMethod): it names the surface
		// where the kernel's has addresses (iokitd/AppleServices.mm). The surface's memory and its two shared
		// regions are mapped here and their addresses written in.
		uint32_t* r = (uint32_t*) (rcv_addr ? rcv_addr : data);
		if (r[5] == 2965 && r[8] == 0 && r[1] >= 44 + r[9])
		{
			// (any client memory words in what a connection answers, among its bytes and its scalars)
			client_memory_words(remote, local, (char*) r + 40, r[9]);
			if (own_from && own_length && r[9] >= 16)
			{
				// (the resource's memory, iokitd's, is the answer's second word, an address by now)
				uint64_t to;
				memcpy(&to, (char*) r + 48, 8);
				if (to && (to >> 40) != 0x415056)
					own_buffer_made(remote, own_from, to, own_length);
			}
			uint32_t* scalars = (uint32_t*) ((char*) r + 40 + ((r[9] + 3) & ~3u));
			if (scalars[0] <= 16 && (char*) (scalars + 1) + 8 * scalars[0] <= (char*) r + r[1])
			{
				client_memory_words(remote, local, (char*) (scalars + 1), 8 * scalars[0]);
				for (uint32_t i = 0; i < scalars[0]; i++)
				{
					uint64_t word;
					memcpy(&word, (char*) (scalars + 1) + 8 * i, 8);
					if ((word >> 32) == 0x41504f52)
					{
						// (a surface's port: surface_port)
						uint64_t port = surface_port(remote, local, (uint32_t) word);
						if (verbose)
							LOG("applehost[%d]: surface %u's port: 0x%llx\n", trace_pid, (uint32_t) word, (unsigned long long) port);
						memcpy((char*) (scalars + 1) + 8 * i, &port, 8);
					}
				}
			}
		}
		if (r[5] == 2965 && r[8] == 0 && r[9] >= 128 && r[1] >= 40 + r[9])
		{
			uint64_t record[3];
			memcpy(record, (const char*) r + 40, sizeof(record));
			if ((record[0] & 0xffffffff00000000ull) == 0x4153524600000000ull)
			{
				uint32_t surface = (uint32_t) record[0];
				surface_connection = remote;
				if ((method_selector == 4 || method_selector == 34) && surface_open(surface, 0, NULL))
				{
					// (a lookup of a surface this process has: see open_surfaces)
					record[0] = ~0ull;
					memcpy((char*) r + 40, record, 8);
					if (verbose)
						LOG("applehost[%d]: surface %u is looked up again: already open here\n", trace_pid, surface);
				}
				else
				{
				struct surface_memory memory = {};
				for (int k = 0; k < 3; k++)
				{
					uint64_t address = 0, size = 0;
					long result = client_memory(remote, local, surface * 4 + k, &address, &size);
					record[k] = result == 0 ? address : 0;
					memory.address[k] = record[k];
					memory.size[k] = size;
					if (verbose)
						LOG("applehost[%d]: surface %u, memory %d = 0x%lx: 0x%llx + 0x%llx\n", trace_pid, surface, k, result, address, size);
				}
				memcpy((char*) r + 40, record, sizeof(record));
				surface_open(surface, 1, &memory);
				}
			}
		}
	}
	if ((options & MACH64_MSG_VECTOR) && (options & 2) && ret == 0)
	{
		// the auxiliary data of a received message: none comes through the old trap. Said so in the buffer for it
		// (its header's size, zero), which otherwise holds what the caller left there.
		const struct mach_msg_vector* v = (const struct mach_msg_vector*) a[0];
		if (v[1].rcv_addr && v[1].rcv_size >= 8)
			memset((void*) v[1].rcv_addr, 0, 8);
		else if (v[1].data && v[1].rcv_size >= 8)
			memset((void*) v[1].data, 0, 8);
	}
	if (verbose && !trace_terse && (options & 2) && ret == 0)
	{
		const uint32_t* r = (const uint32_t*) (rcv_addr ? rcv_addr : data);
		LOG("applehost: mach_msg2: received id %u, %u bytes: %x %x %x %x %x %x %x %x\n", r[5], r[1], r[6], r[7], r[8], r[9], r[10], r[11],
			r[12], r[13]);
		if (r[5] >= 0x10000000 && r[1] > 28 && r[1] <= rcv_size)
		{
			// an XPC message: its text
			char text[400];
			uint32_t n = r[1] - 24 < sizeof(text) - 1 ? r[1] - 24 : sizeof(text) - 1;
			for (uint32_t i = 0; i < n; i++)
			{
				char c = ((const char*) r)[24 + i];
				text[i] = c >= 32 && c < 127 ? c : '.';
			}
			text[n] = 0;
			LOG("applehost: mach_msg2: received xpc: %s\n", text);
		}
	}
	return ret;
}

// ---------------------------------------------------------------------------------------------------------------------
// Threads. Apple's libpthread registers where a new thread and a workqueue thread start (bsdthread_register); the
// emulation starts them there, on its own side of the fence: Linux's thread pointer in the thread register, and a
// TSD base (for Darling's libraries) that it computed for Darling's libpthread, not Apple's. So it is given entry
// points here instead, which give the thread its two identities and go on to Apple's.

#define SYS_bsdthread_register 366
#define LINUX_NR_munmap 215
#define KERNEL_TSD_SIZE 0x8000
#define WQ_FLAG_THREAD_REUSE 0x00020000
#define MACH_TRAP_thread_self_ 27

struct registration_data // libpthread's _pthread_registration_data, its first fields
{
	uint64_t version, dispatch_queue_offset, main_qos;
	uint32_t tsd_offset;
};

static uint64_t apple_thread_start, apple_wqthread_start, apple_tsd_offset;
static uint64_t darling_thread_start, darling_wqthread_start, darling_tsd_offset;
extern void applehost_thread_entry(void);
extern void applehost_wqthread_entry(void);

struct jump
{
	uint64_t entry, tp;
};

// the kernel side's TSD of a thread Apple's libpthread made: a block of its own, laid out as Darling's libpthread
// lays out a thread (its TSD at darling_tsd_offset), with the slots Darling's libraries read before they write
// (`at`: where the block is to be, the low end of the Linux thread's own stack, which goes with the thread; 0: mapped
// here, and never given back. A block mapped for every thread, with the alternate signal stack the emulation maps
// for each and did not unmap either, was three mappings a thread: a process ended at its 21,000th to 26,000th
// thread, out of the 65,530 mappings Linux allows it: tools/threads/churn.c.)
static uint64_t* kernel_identity(uint64_t self, uint64_t at)
{
	long block = (long) at;
	if (at)
		memset((void*) at, 0, KERNEL_TSD_SIZE); // (glibc hands a stack on from thread to thread)
	else
		block = linux_syscall(0, KERNEL_TSD_SIZE, 3, 0x22 /* MAP_PRIVATE | MAP_ANONYMOUS */, -1, 0, LINUX_NR_mmap);
	if (block < 0 && block > -4096)
		return NULL;
	uint64_t* tsd = (uint64_t*) (block + darling_tsd_offset);
	tsd[0] = block;                         // pthread_self, for Darling's libpthread: this block
	tsd[1] = block + KERNEL_TSD_SIZE - 64;  // where the kernel side's errno is
	_thread_set_tsd_base(tsd);
	long none[9] = { 0 };
	tsd[3] = (uint32_t) mach(MACH_TRAP_thread_self_, none);
	return tsd;
}

// From the emulation, as a new thread's first act on the kernel side (before the emulation keeps anything in "the
// thread's TSD"): the kernel side's identity of a thread of Apple's libpthread, or of a workqueue thread.
// (twice per thread: from mldr's new thread, where "the kernel" sets its TSD base, with that base (bit 2 of the
// second argument); and from the emulation's thread wrapper, with the thread itself: nothing left to do by then.)
static void thread_adopt_hook(void* thread, int how)
{
	bool workqueue = how & 1, base = how & 2;
	uint64_t self = base ? (uint64_t) thread - apple_tsd_offset : (uint64_t) thread;
	if (!apple_thread_start || (!workqueue && self >= KERNEL_SIDE))
		return; // a thread of Darling's own libpthread
	long tid = linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid);
	struct thread_entry* t = thread_entry(tid, true);
	if (!t)
		return;
	uint64_t tp = get_tp();
	if (!base && t->native_tp == tp && t->kernel_tsd)
		return;
	t->native_tp = tp;
	t->apple_tsd = (uint64_t) zero_tsd;
	t->wq_self = t->wq_stack = 0;
	// (from mldr's darling_thread_entry, on the Linux thread's own stack: what is below here is free once that
	// function has gone to the thread's Apple stack, and stays so. See serve_call.)
	uint64_t block = 0;
	if (base)
	{
		t->host_stack = ((uint64_t) __builtin_frame_address(0) - 0x1000) & ~15ull;
		// where it ends: the start of the mapping it is in, above glibc's guard (below), which Linux says
		// without the text of /proc/self/maps being read (PROCMAP_QUERY, Linux 6.11). Failing that, a guess that
		// is inside it: the thread's own start took less than 64 KB of its 512.
		struct { uint64_t size, flags, address, start, end, vma_flags, page_size, offset, inode; uint32_t major, minor, name_size, build_size;
			uint64_t name, build; } query = { .size = 104, .address = t->host_stack };
		long maps = linux_syscall(-100, (long) "/proc/self/maps", 0 /* O_RDONLY */ | 02000000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
		long r = maps >= 0 ? linux_syscall(maps, 0xC0686611 /* PROCMAP_QUERY */, (long) &query, 0, 0, 0, 29 /* ioctl */) : -1;
		if (maps >= 0)
			linux_syscall(maps, 0, 0, 0, 0, 0, 57 /* close */);
		// (glibc's guard: up to 2.39 a mapping of its own below the stack, so the start of the stack's mapping was
		// above it; from 2.43 (Ubuntu 26.04) a guard region inside the same mapping (MADV_GUARD_INSTALL), so the start
		// of the mapping is the guard, and the block written there faulted, SEGV_MAPERR, in a loop: no Apple program
		// started. glibc's guard on arm64 is 64 KB at least (ARCH_MIN_GUARD_SIZE), and mldr's threads take the
		// default: the stack's bottom is above it either way, at the cost of 64 KB of 512 on an older glibc.)
		const uint64_t glibc_guard = 0x10000;
		const bool known = r == 0 && query.start < t->host_stack && t->host_stack - query.start <= 16 * HOST_STACK_SIZE &&
			query.start + glibc_guard + KERNEL_TSD_SIZE < t->host_stack;
		t->host_bottom = known ? query.start + glibc_guard : t->host_stack - (HOST_STACK_SIZE - 0x10000);
		// The kernel side's block of the thread is the low end of that stack, and the emulation's stack ends above
		// it. Only where Linux has said where the stack ends: a guess is good enough to tell whether the thread is
		// on that stack, not to write 32 KB at (a stack smaller than mldr's 512 KB would have its guard page
		// there). Without the answer (a kernel before 6.11; Nimbus' containers run 6.18) the block is mapped, as
		// it was before, and stays behind when the thread ends.
		if (known)
		{
			block = t->host_bottom;
			t->host_bottom += KERNEL_TSD_SIZE;
		}
	}
	t->kernel_tsd = kernel_identity(self, block);
}

// The ending thread's port name goes, as on a Mac (from the emulation's bsdthread_terminate, as late as XNU does it:
// after the rest of the thread's exit, before it checks out). Two references: the send right libpthread was given at
// the thread's start and passes as `port` (XNU's bsdthread_terminate gives it back), and the kernel side's own, taken
// in kernel_identity (its TSD's slot 3) when that is the same name. (A forked child's thread keeps its parent's block,
// whose name is not the child's: nothing of it is dropped then.) Kept, every thread that ended left its name behind,
// a dead name with both: a process that had made some hundreds of thousands of threads had that many names, and its
// new threads then started with no port (libpthread traps at their start; tools/threads/thread-ports.c).
static void thread_ports_hook(int port)
{
	if (!port)
		return;
	long none[9] = { 0 };
	long task = task_self_name ? task_self_name : mach(MACH_TRAP_task_self, none);
	extern void* sys_thread_get_tsd_base(void);
	const uint64_t* tsd = (const uint64_t*) sys_thread_get_tsd_base();
	bool own = tsd && (uint32_t) tsd[3] == (uint32_t) port;
	long given[9] = { task, (uint32_t) port };
	mach(18 /* mach_port_deallocate */, given);
	if (own)
	{
		long mine[9] = { task, (uint32_t) port };
		mach(18 /* mach_port_deallocate */, mine);
	}
}

static struct thread_entry* adopt(uint64_t self, uint64_t apple_tsd)
{
	long tid = linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid);
	struct thread_entry* t = thread_entry(tid, true);
	if (!t)
	{
		LOG("applehost: too many threads\n");
		last_words("process %ld: too many threads: the process is ended\n", linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */));
		linux_syscall(71, 0, 0, 0, 0, 0, 94);
	}
	uint64_t tp = get_tp();
	if (t->native_tp != tp)
	{
		// a new thread (or a Linux thread ID used again)
		t->native_tp = tp;
		t->kernel_tsd = kernel_identity(self, 0);
	}
	if (t->kernel_tsd)
		t->port = (uint32_t) t->kernel_tsd[3];
	t->apple_tsd = apple_tsd;
	// the emulation starts its threads with signals blocked; Apple's code needs its system calls delivered
	unsigned long sigsys_bit = 1ul << (LINUX_SIGSYS - 1);
	linux_syscall(1 /* SIG_UNBLOCK */, (long) &sigsys_bit, 0, 8, 0, 0, LINUX_NR_rt_sigprocmask);
	return t;
}

// from applehost_thread_entry: x0 is the thread (its pthread_t), the stack is the thread's own
struct jump applehost_adopt_thread(uint64_t self, uint64_t* arguments)
{
	// a thread of Darling's own libpthread (the kernel side's helpers): its structures are the kernel side's
	if (self >= KERNEL_SIDE || !apple_thread_start)
		return (struct jump) { darling_thread_start, 0 };
	struct thread_entry* t = adopt(self, self + apple_tsd_offset);
	// the thread's port, its second argument: this thread's own, whatever the emulation read from a TSD
	if (t->port)
		arguments[1] = t->port;
	return (struct jump) { apple_thread_start, t->apple_tsd };
}

#ifdef APPLEHOST_ONE_IMAGE
// A thread of the kernel side's own, for the emulation: it starts the thread that hands a workqueue's events on
// (kevent_qos.c, wq_start_manager) with the pthread_create of "the libSystem", which was Darling's. Here it is this:
// a thread made by the emulation's bsdthread_create like any other, whose structure is a block of the kernel side's
// (its TSD, as kernel_identity lays it out) with its stack above it. It comes in by applehost_thread_entry, which
// sends a thread whose structure is on the kernel side to darling_thread_start: once Darling's libpthread's entry,
// now helper_thread. Never joined, and its memory is not given back: the emulation starts one a process.
#define HELPER_STACK 0x40000

static void helper_thread(uint64_t self, uint64_t port, void* (*function)(void*), void* argument)
{
	// Its TSD is where the emulation has put it already (the block's, at the same offset), with what the emulation
	// keeps there for a thread from its start: the socket of its own for calls of the server among it. Not to be
	// wiped (kernel_identity clears a block it is given): without that socket the thread's calls went out on the
	// first thread's, and took the first thread's answers (ibtoold's main thread waited for ever for a message this
	// thread had been given). Only what a thread of Darling's libpthread would have had besides: itself and errno.
	uint64_t* tsd = (uint64_t*) (self + darling_tsd_offset);
	if (!tsd[0])
		tsd[0] = self;
	if (!tsd[1])
		tsd[1] = self + KERNEL_TSD_SIZE - 64;
	// The emulation starts a thread with every signal blocked, and Darling's libpthread then gave the thread its
	// maker's mask. The server's own signals must reach this thread: it asks a thread to do things in its process by
	// one of them (to copy a Mach message a kqueue is waiting for, among them), and waits for it.
	unsigned long servers = 0xful << 31; // Linux signals 32 to 35
	linux_syscall(1 /* SIG_UNBLOCK */, (long) &servers, 0, 8, 0, 0, LINUX_NR_rt_sigprocmask);
	function(argument);
	for (;;)
	{
		struct { long seconds, nanoseconds; } hour = { 3600, 0 };
		linux_syscall((long) &hour, 0, 0, 0, 0, 0, 101 /* nanosleep */);
	}
}

int applehost_pthread_create(void** thread, const void* attributes, void* (*function)(void*), void* argument)
{
	long block = linux_syscall(0x4d0000000000l, KERNEL_TSD_SIZE + HELPER_STACK, 3, 0x22 /* MAP_PRIVATE | MAP_ANONYMOUS */, -1, 0, LINUX_NR_mmap);
	if (block < 0 && block > -4096)
		return 35; // EAGAIN
	darling_thread_start = (uint64_t) helper_thread;
	long args[9] = { (long) function, (long) argument, block + KERNEL_TSD_SIZE + HELPER_STACK, block,
		0x01000000 /* PTHREAD_START_CUSTOM */ | 0x04000000 /* PTHREAD_START_DETACHED */ };
	long made = bsd(360 /* bsdthread_create */, args);
	if (made < 0 && made > -4096)
		return (int) -made;
	if (thread)
		*thread = (void*) block;
	return 0;
}
#endif

struct kevent_qos
{
	uint64_t ident;
	int16_t filter;
	uint16_t flags;
	int32_t qos;
	uint64_t udata;
	uint32_t fflags, xflags;
	int64_t data;
	uint64_t ext[4];
};

// Mach port sources that were just deleted. XNU delivers no event of a source after the call that deletes it;
// the emulation can still start a workqueue thread with one it had queued, and libdispatch then reads the source
// it has freed (WindowServer died of it soon after a login). An event of a port source whose deletion was asked
// for and that has not been added again is taken out of what a thread is started with. (By the source's own
// word, udata, with the port: a port's name is given out again.)
static struct { uint64_t ident, udata; } deleted_sources[256];
static unsigned deleted_next;

static void note_source_changes(const struct kevent_qos* changes, long count)
{
	for (long i = 0; changes && i < count; i++)
	{
		if (changes[i].filter != -8 /* EVFILT_MACHPORT */)
			continue;
		if (changes[i].flags & 2 /* EV_DELETE */)
		{
			unsigned slot = __atomic_fetch_add(&deleted_next, 1, __ATOMIC_RELAXED) % (sizeof(deleted_sources) / sizeof(deleted_sources[0]));
			deleted_sources[slot].udata = changes[i].udata;
			deleted_sources[slot].ident = changes[i].ident;
		}
		else if (changes[i].flags & 1 /* EV_ADD */)
			for (unsigned k = 0; k < sizeof(deleted_sources) / sizeof(deleted_sources[0]); k++)
				if (deleted_sources[k].ident == changes[i].ident && deleted_sources[k].udata == changes[i].udata)
					deleted_sources[k].ident = 0;
	}
}

static bool source_deleted(const struct kevent_qos* event)
{
	if (event->filter != -8 || !event->ident)
		return false;
	for (unsigned k = 0; k < sizeof(deleted_sources) / sizeof(deleted_sources[0]); k++)
		if (deleted_sources[k].ident == event->ident && deleted_sources[k].udata == event->udata)
			return true;
	return false;
}

// workqueue threads are Apple's libdispatch's only (the kernel side asks for none)
struct jump applehost_adopt_wqthread(uint64_t self, uint64_t* arguments)
{
	if (!apple_wqthread_start)
		return (struct jump) { darling_wqthread_start, 0 };
	// A thread started again (WQ_FLAG_THREAD_REUSE) is handed what the emulation read back from "the thread's TSD and
	// structure", which are the kernel side's here: the thread and its stack are the ones it was first started with.
	long tid = linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid);
	struct thread_entry* known = thread_entry(tid, false);
	if (known && known->wq_self && (arguments[4] & WQ_FLAG_THREAD_REUSE))
	{
		self = arguments[0] = known->wq_self;
		arguments[2] = known->wq_stack;
	}
	else if (known)
	{
		known->wq_self = self;
		known->wq_stack = arguments[2];
	}
	struct thread_entry* t = adopt(self, self + apple_tsd_offset);
	if ((arguments[4] & 0x000c0000) && arguments[3])
	{
		// (events of sources deleted since: see note_source_changes. After a workloop's ID, where there is one.)
		struct kevent_qos* events = (struct kevent_qos*) arguments[3];
		int count = (int) arguments[5], kept = 0;
		for (int i = 0; i < count; i++)
		{
			if (source_deleted(&events[i]))
			{
				if (verbose)
					LOG("applehost[%d]: an event of port 0x%llx, a source deleted since, is dropped\n", trace_pid, events[i].ident);
				continue;
			}
			if (kept != i)
				events[kept] = events[i];
			kept++;
		}
		arguments[5] = (uint64_t) kept;
	}
	if (verbose && !trace_terse)
		LOG("applehost: workqueue thread: self 0x%llx, port 0x%llx -> 0x%x, flags 0x%llx\n", self, arguments[1], t->port, arguments[4]);
	if (verbose && !trace_terse && (arguments[4] & 0x000c0000) && arguments[3])
	{
		// the events it is started with (WQ_FLAG_THREAD_KEVENT, WQ_FLAG_THREAD_WORKLOOP: after the workloop's ID)
		const struct kevent_qos* events = (const struct kevent_qos*) arguments[3];
		int count = (int) arguments[5];
		for (int i = 0; i < count && i < 8; i++)
		{
			LOG("applehost:   event: ident 0x%llx filter %d flags 0x%x fflags 0x%x data %lld ext 0x%llx %lld\n", events[i].ident, events[i].filter,
				events[i].flags, events[i].fflags, events[i].data, events[i].ext[0], events[i].ext[1]);
			if (events[i].filter == -8 && events[i].ext[0] && events[i].ext[1] >= 24 && events[i].fflags == 0)
			{
				// (a message that came with the event: its ID and size, and its trailer: type, size, sequence, the
				// sender's security token, then its audit token, whose sixth word is the sender's process)
				const uint32_t* m = (const uint32_t*) events[i].ext[0];
				const uint32_t* trailer = (const uint32_t*) ((const char*) m + ((m[1] + 3) & ~3u));
				LOG("applehost:   message %u, %u bytes; trailer %x %x %x; %x %x; %x %x %x %x %x %x %x %x\n", m[5], m[1], trailer[0], trailer[1], trailer[2],
					trailer[3], trailer[4], trailer[5], trailer[6], trailer[7], trailer[8], trailer[9], trailer[10], trailer[11], trailer[12]);
			}
		}
	}
	if (t->port)
		arguments[1] = t->port;
	return (struct jump) { apple_wqthread_start, t->apple_tsd };
}

// The entries themselves: every argument register is Apple's (thread_start and start_wqthread take six), kept
// across the call above; then the thread register, and on to the entry.
__asm__(".text\n.align 2\n"
		".globl _applehost_thread_entry\n"
		"_applehost_thread_entry:\n"
		"	stp x0, x1, [sp, #-80]!\n"
		"	stp x2, x3, [sp, #16]\n"
		"	stp x4, x5, [sp, #32]\n"
		"	stp x6, x7, [sp, #48]\n"
		"	stp x29, x30, [sp, #64]\n"
		"	mov x1, sp\n"
		"	bl _applehost_adopt_thread\n"
		"	b Lapplehost_enter_thread\n"
		".globl _applehost_wqthread_entry\n"
		"_applehost_wqthread_entry:\n"
		"	stp x0, x1, [sp, #-80]!\n"
		"	stp x2, x3, [sp, #16]\n"
		"	stp x4, x5, [sp, #32]\n"
		"	stp x6, x7, [sp, #48]\n"
		"	stp x29, x30, [sp, #64]\n"
		"	mov x1, sp\n"
		"	bl _applehost_adopt_wqthread\n"
		"Lapplehost_enter_thread:\n"
		"	mov x16, x0\n"
		"	mov x17, x1\n"
		"	ldp x29, x30, [sp, #64]\n"
		"	ldp x6, x7, [sp, #48]\n"
		"	ldp x4, x5, [sp, #32]\n"
		"	ldp x2, x3, [sp, #16]\n"
		"	ldp x0, x1, [sp], #80\n"
		"	cbz x17, 1f\n"
		"	msr tpidr_el0, x17\n"
		"1:	br x16\n");

static long bsdthread_register(long* args)
{
	const struct registration_data* data = (const struct registration_data*) args[3];
	if (!darling_thread_start)
	{
		// what Darling's own libpthread registered when this program started
		darling_thread_start = (uint64_t) *kernel->thread_entry;
		darling_wqthread_start = (uint64_t) *kernel->wqthread_entry;
	}
	apple_thread_start = args[0];
	apple_wqthread_start = args[1];
	apple_tsd_offset = data && args[4] >= sizeof(*data) ? data->tsd_offset : 0;
	args[0] = (long) applehost_thread_entry;
	args[1] = (long) applehost_wqthread_entry;
	long features = bsd(SYS_bsdthread_register, args);
	// The main thread's handles as Apple's libpthread has them: its pthread, and so its dispatch queue's slot (the
	// emulation registered the kernel side's own, whose slot is always empty). The server answers the slot's address
	// (THREAD_IDENTIFIER_INFO's dispatch_qaddr), from which a crash report names a thread's queue, as the Mac's names
	// the crashed main thread's "com.apple.main-thread". The other threads come in with Apple's pthread already.
	extern void __darling_set_thread_handles(uintptr_t pthread_handle) __attribute__((weak)); // (patch-crash.py)
	struct thread_entry* main_thread = thread_entry(linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid), false);
	if (features >= 0 && __darling_set_thread_handles && main_thread && main_thread->apple_tsd
			&& main_thread->apple_tsd != (uint64_t) zero_tsd)
		__darling_set_thread_handles(main_thread->apple_tsd - apple_tsd_offset);
	if (verbose)
		LOG("applehost: bsdthread_register: Apple's thread_start 0x%llx, start_wqthread 0x%llx, TSD at +0x%llx; features 0x%lx\n",
			apple_thread_start, apple_wqthread_start, apple_tsd_offset, features);
	return features;
}

// sysctl names of today's XNU that the emulation does not have, which launchd reads (and stops without) or sets at
// boot. Numbers of our own stand for them: { SYSCTL_OWN, index }.
#define SYSCTL_OWN 0x7a7a
static struct own_sysctl
{
	const char* name;
	char value[64];
	size_t length;
} own_sysctls[] = {
	{ "hw.cpusubtype", { 2 }, 4 }, // arm64e, as Apple silicon says (the emulation says 0, any arm64, and `log` then reads
	                               // a program's format strings out of the other slice of its file: garbled messages)
	{ "hw.ephemeral_storage", { 0 }, 4 },
	// (the sandbox's sentinel, a string of the kernel's that Security.framework reads while it makes a keychain's
	// file; without it `security create-keychain` removes the file it has just made and says the keychain "could
	// not be found")
	// Developer Mode is on, as on a Mac that has Xcode: the simulator's DTServiceHub asks (DTHostInDeveloperMode) and
	// otherwise ends at once with "DTServiceHub cannot load in current boot environment". xcodebuild starts a test's
	// runner app waiting for a debugger and has that service set it going, so no UI test ever ran: the runner stayed
	// stopped and xcodebuild waited.
	{ "security.mac.amfi.developer_mode_status", { 1 }, 4 },
	{ "security.mac.sandbox.sentinel", "sb-0000000000000000", 20 },
	{ "hw.machine", "arm64", 6 }, // (a Mac's; the emulation says Linux's "aarch64")
	{ "hw.mempath", { 0 }, 4 },
	{ "hw.model", "VirtualMac2,1", 14 }, // (with hw.target below: a virtual Mac. trustd's analytics throw without a model)
	{ "hw.osenvironment", "", 1 },
	// (what MobileGestalt answers ProductType from, as macOS 27 has it beside hw.model: without it the answer is nil,
	// and geod, whose GeoServices force-unwraps it at its start, ends with a trap at every start, a crash loop)
	{ "hw.product", "VirtualMac2,1", 14 },
	{ "hw.target", "VMA2MACOSAP", 12 },
	// (hw.tbfrequency is the emulation's: the host counter's 24 MHz, which is the Mac's and agrees with apple_ticks)
	{ "kern.bootobjectspath", "", 1 },
	{ "kern.bootuuid", "", 1 },
	{ "kern.dyld_flags", { 0 }, 4 },
	{ "kern.hv_vmm_present", { 1 }, 4 }, // not on Apple's hardware (watchdogd then goes without its kernel driver)
	{ "kern.initproc_spawned", { 0 }, 4 },
	{ "kern.iossupportversion", "27.0", 5 },
	{ "kern.minimalboot", { 0 }, 4 },
	// (the emulation says 49152 and counts Linux's open files in kern.num_files, the whole machine's: CoreSimulator
	// then refuses to boot a device, "insufficient system resources". Linux has no such limit to run into.)
	{ "kern.maxfiles", { 0, 0, 0x40 }, 4 },
	// the root's own version (set from its SystemVersion.plist when a program starts; the emulation names the
	// macOS Darling was made for). What `if #available` asks: with an old answer SwiftUI's controlActiveState
	// setter calls itself until the stack ends (SecurityAgent, as it made the login window).
	{ "kern.osproductversion", "27.0", 5 },
	{ "kern.osproductversioncompat", "10.16", 6 },
	{ "kern.osreleasetype", "User", 5 },
	// (512 and 64, XNU's own: opendirectoryd lets half the first in at once, and with no answer lets none in)
	{ "kern.wq_max_threads", { 0, 2 }, 4 },
	{ "kern.wq_max_constrained_threads", { 64 }, 4 },
	{ "kern.osvariant_status", { 0 }, 8 },
	{ "kern.serverperfmode", { 0 }, 4 },
	{ "security.mac.amfi.allow_only_platform_code", { 0 }, 4 },
	{ "security.mac.img4.ignition_blob", { 0 }, 4 },
	{ "security.mac.lockdown_mode_state", { 0 }, 4 },
	{ "security.mac.lockdown_mode_state_public", { 0 }, 4 },
	{ "net.necp.drop_dest_level", { 0 }, 4 },
	// The processor, as a virtual Mac answers: family and subfamily 0 (Apple's VMs say so too, as no chip of theirs),
	// and its features (hw.optional.*), which Accelerate, the ML runtimes and others choose their code by. The
	// emulation had none of these names, so every such question failed. The features' values are the Linux
	// processor's own (its HWCAPs), filled in at the first question (hw_optional_fill): never a feature the CPU or
	// the kernel doesn't give this process.
	{ "hw.cpufamily", { 0 }, 4 },
	{ "hw.cpusubfamily", { 0 }, 4 },
	{ "hw.optional.arm64", { 1 }, 4 },
	{ "hw.optional.floatingpoint", { 0 }, 4 },
	{ "hw.optional.AdvSIMD", { 0 }, 4 },
	{ "hw.optional.neon", { 0 }, 4 },
	{ "hw.optional.neon_hpfp", { 0 }, 4 },
	{ "hw.optional.neon_fp16", { 0 }, 4 },
	{ "hw.optional.AdvSIMD_HPFPCvt", { 0 }, 4 },
	{ "hw.optional.armv8_crc32", { 0 }, 4 },
	{ "hw.optional.armv8_1_atomics", { 0 }, 4 },
	{ "hw.optional.armv8_2_fhm", { 0 }, 4 },
	{ "hw.optional.armv8_2_sha512", { 0 }, 4 },
	{ "hw.optional.armv8_2_sha3", { 0 }, 4 },
	{ "hw.optional.armv8_3_compnum", { 0 }, 4 },
	{ "hw.optional.ucnormal_mem", { 1 }, 4 },
	{ "hw.optional.arm.FEAT_FP16", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_AES", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_PMULL", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SHA1", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SHA256", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SHA512", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SHA3", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_CRC32", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_LSE", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_RDM", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_DotProd", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_FHM", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_JSCVT", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_FCMA", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_LRCPC", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_LRCPC2", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_DPB", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_DPB2", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_FlagM", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_FlagM2", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_FRINTTS", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SSBS", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SB", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_DIT", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_LSE2", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_I8MM", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_BF16", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_BTI", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_ECV", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_AFP", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_RPRES", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_WFxT", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_CSSC", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_PAuth", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SME", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SME2", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SME_F64F64", { 0 }, 4 },
	{ "hw.optional.arm.FEAT_SME_I16I64", { 0 }, 4 },
	{ "hw.optional.arm.SME_F32F32", { 0 }, 4 },
	{ "hw.optional.arm.SME_BI32I32", { 0 }, 4 },
	{ "hw.optional.arm.SME_B16F32", { 0 }, 4 },
	{ "hw.optional.arm.SME_F16F32", { 0 }, 4 },
	{ "hw.optional.arm.SME_I8I32", { 0 }, 4 },
	{ "hw.optional.arm.SME_I16I32", { 0 }, 4 },
};

// Each feature above and the Linux HWCAP it is (Linux's uapi asm/hwcap.h): word 1 = AT_HWCAP, 2 = AT_HWCAP2; word 0 =
// left as the table has it (hw.optional.arm64 and ucnormal_mem: 1 on every arm64).
static const struct
{
	const char* name;
	unsigned char word, bit;
} hw_optional_bits[] = {
	{ "hw.optional.floatingpoint", 1, 0 },        // FP
	{ "hw.optional.AdvSIMD", 1, 1 },              // ASIMD
	{ "hw.optional.neon", 1, 1 },
	{ "hw.optional.neon_hpfp", 1, 10 },           // ASIMDHP
	{ "hw.optional.neon_fp16", 1, 10 },
	{ "hw.optional.AdvSIMD_HPFPCvt", 1, 10 },
	{ "hw.optional.armv8_crc32", 1, 7 },          // CRC32
	{ "hw.optional.armv8_1_atomics", 1, 8 },      // ATOMICS
	{ "hw.optional.armv8_2_fhm", 1, 23 },         // ASIMDFHM
	{ "hw.optional.armv8_2_sha512", 1, 21 },      // SHA512
	{ "hw.optional.armv8_2_sha3", 1, 17 },        // SHA3
	{ "hw.optional.armv8_3_compnum", 1, 14 },     // FCMA
	{ "hw.optional.arm.FEAT_FP16", 1, 9 },        // FPHP
	{ "hw.optional.arm.FEAT_AES", 1, 3 },
	{ "hw.optional.arm.FEAT_PMULL", 1, 4 },
	{ "hw.optional.arm.FEAT_SHA1", 1, 5 },
	{ "hw.optional.arm.FEAT_SHA256", 1, 6 },      // SHA2
	{ "hw.optional.arm.FEAT_SHA512", 1, 21 },
	{ "hw.optional.arm.FEAT_SHA3", 1, 17 },
	{ "hw.optional.arm.FEAT_CRC32", 1, 7 },
	{ "hw.optional.arm.FEAT_LSE", 1, 8 },
	{ "hw.optional.arm.FEAT_RDM", 1, 12 },        // ASIMDRDM
	{ "hw.optional.arm.FEAT_DotProd", 1, 20 },    // ASIMDDP
	{ "hw.optional.arm.FEAT_FHM", 1, 23 },
	{ "hw.optional.arm.FEAT_JSCVT", 1, 13 },
	{ "hw.optional.arm.FEAT_FCMA", 1, 14 },
	{ "hw.optional.arm.FEAT_LRCPC", 1, 15 },
	{ "hw.optional.arm.FEAT_LRCPC2", 1, 26 },     // ILRCPC
	{ "hw.optional.arm.FEAT_DPB", 1, 16 },        // DCPOP
	{ "hw.optional.arm.FEAT_DPB2", 2, 0 },        // DCPODP
	{ "hw.optional.arm.FEAT_FlagM", 1, 27 },
	{ "hw.optional.arm.FEAT_FlagM2", 2, 7 },
	{ "hw.optional.arm.FEAT_FRINTTS", 2, 8 },     // FRINT
	{ "hw.optional.arm.FEAT_SSBS", 1, 28 },
	{ "hw.optional.arm.FEAT_SB", 1, 29 },
	{ "hw.optional.arm.FEAT_DIT", 1, 24 },
	{ "hw.optional.arm.FEAT_LSE2", 1, 25 },       // USCAT
	{ "hw.optional.arm.FEAT_I8MM", 2, 13 },
	{ "hw.optional.arm.FEAT_BF16", 2, 14 },
	{ "hw.optional.arm.FEAT_BTI", 2, 17 },
	{ "hw.optional.arm.FEAT_ECV", 2, 19 },
	{ "hw.optional.arm.FEAT_AFP", 2, 20 },
	{ "hw.optional.arm.FEAT_RPRES", 2, 21 },
	{ "hw.optional.arm.FEAT_WFxT", 2, 31 },
	{ "hw.optional.arm.FEAT_CSSC", 2, 34 },
	{ "hw.optional.arm.FEAT_PAuth", 1, 30 },      // PACA (0 where the kernel has pointer authentication off)
	{ "hw.optional.arm.FEAT_SME", 2, 23 },
	{ "hw.optional.arm.FEAT_SME2", 2, 37 },
	{ "hw.optional.arm.FEAT_SME_F64F64", 2, 25 },
	{ "hw.optional.arm.FEAT_SME_I16I64", 2, 24 },
	{ "hw.optional.arm.SME_F32F32", 2, 29 },
	{ "hw.optional.arm.SME_BI32I32", 2, 40 },
	{ "hw.optional.arm.SME_B16F32", 2, 28 },
	{ "hw.optional.arm.SME_F16F32", 2, 27 },
	{ "hw.optional.arm.SME_I8I32", 2, 26 },
	{ "hw.optional.arm.SME_I16I32", 2, 39 },
};

static int own_sysctl_index(const char* name, size_t length);

// hw.optional.*'s values from this process's auxiliary vector (/proc/self/auxv: AT_HWCAP 16, AT_HWCAP2 26), once.
static void hw_optional_fill(void)
{
	static int filled;
	if (__atomic_exchange_n(&filled, 1, __ATOMIC_ACQ_REL))
		return;
	uint64_t hwcap[3] = { 0, 0, 0 }, auxv[2 * 64];
	long fd = linux_syscall(-100, (long) "/proc/self/auxv", 0 /* O_RDONLY */ | 02000000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
	long got = fd >= 0 ? linux_syscall(fd, (long) auxv, sizeof(auxv), 0, 0, 0, 63 /* read */) : -1;
	if (fd >= 0)
		linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
	for (long i = 0; got > 0 && i + 1 < got / 8 && auxv[i] != 0 /* AT_NULL */; i += 2)
	{
		if (auxv[i] == 16)
			hwcap[1] = auxv[i + 1];
		else if (auxv[i] == 26)
			hwcap[2] = auxv[i + 1];
	}
	for (unsigned i = 0; i < sizeof(hw_optional_bits) / sizeof(hw_optional_bits[0]); i++)
	{
		int index = own_sysctl_index(hw_optional_bits[i].name, strlen(hw_optional_bits[i].name) + 1);
		if (index >= 0)
			own_sysctls[index].value[0] = (hwcap[hw_optional_bits[i].word] >> hw_optional_bits[i].bit) & 1;
	}
}

static int own_sysctl_index(const char* name, size_t length)
{
	for (unsigned i = 0; i < sizeof(own_sysctls) / sizeof(own_sysctls[0]); i++)
		if (strncmp(own_sysctls[i].name, name, length) == 0 && own_sysctls[i].name[strnlen(name, length)] == 0)
			return (int) i;
	return -1;
}

static long own_sysctl(int index, void* old, size_t* old_length, const void* new, size_t new_length)
{
	if (index < 0 || index >= (int) (sizeof(own_sysctls) / sizeof(own_sysctls[0])))
		return -2; // ENOENT
	struct own_sysctl* v = &own_sysctls[index];
	if (strncmp(v->name, "hw.optional.", 12) == 0)
		hw_optional_fill();
	if (old_length)
	{
		if (old && *old_length < v->length)
			return -12; // ENOMEM
		if (old)
			memcpy(old, v->value, v->length);
		*old_length = v->length;
	}
	if (new && new_length && new_length <= sizeof(v->value))
	{
		memset(v->value, 0, sizeof(v->value));
		memcpy(v->value, new, new_length);
		v->length = new_length;
	}
	return 0;
}


static void answer(struct linux_mcontext* mc, long ret)
{
	if (ret < 0 && ret >= -4095)
	{
		mc->x[0] = -ret;
		mc->pstate |= PSTATE_C;
	}
	else
	{
		mc->x[0] = ret;
		mc->pstate &= ~PSTATE_C;
	}
}

// Orphans. A process whose parent ends becomes process 1's child, on Linux as in XNU; XNU itself then takes such a
// child away when it ends (it never asks launchd, which waits only for the processes it started). Linux leaves
// it a zombie until its new parent waits, and launchd never does: the zombies stayed for good, in the process group
// they were started in. Bazel's process-wrapper waits until a command's group holds only its leader: one grandchild
// that had outlived its parent, and no action ever finished. So in process 1: the processes launchd itself starts
// are noted (posix_spawn, fork), and a zombie child that is none of them is waited for here, on launchd's way into a
// system call (a child's end sends it SIGCHLD, so it comes this way), at most every 100 ms.
// A note is a process ID with the process's start, not the ID alone: IDs are used again (they go round at 99,999), and
// an orphan with the ID of one launchd had started hours ago was left for launchd, which knows nothing of it: a zombie
// for good, one in twenty after 100,000 processes, and Bazel waited for ever again.
#define PROCESS_IDS (1 << 22) // Linux's largest
#define START_UNKNOWN UINT32_MAX
static uint32_t launchd_started[PROCESS_IDS]; // the start of the process launchd started with this ID; 0: none did
static int launchd_starting;
static bool process_start(long pid, unsigned long long* start, long* parent);
static void note_started(long pid)
{
	// (a child that has ended already is a zombie until launchd waits for it, so its start can be read still)
	unsigned long long start = 0;
	long parent;
	if (pid <= 0 || pid >= PROCESS_IDS)
		return;
	bool known = process_start(pid, &start, &parent) && (uint32_t) start;
	__atomic_store_n(&launchd_started[pid], known ? (uint32_t) start : START_UNKNOWN, __ATOMIC_RELAXED);
	// (a note without a start holds for whoever has the ID later, so an orphan could stay: not seen yet, said if it is)
	if (!known)
		LOG("applehost: process %ld, started by launchd, has no start that can be read: an orphan with its ID will stay\n", pid);
}
static void reap_orphans(void)
{
	static uint64_t last;
	static int busy;
	struct { long seconds, nanoseconds; } now;
	if (linux_syscall(1 /* CLOCK_MONOTONIC */, (long) &now, 0, 0, 0, 0, 113 /* clock_gettime */) != 0)
		return;
	uint64_t t = (uint64_t) now.seconds * 1000 + now.nanoseconds / 1000000, before = __atomic_load_n(&last, __ATOMIC_RELAXED);
	if (t - before < 100 || __atomic_load_n(&launchd_starting, __ATOMIC_ACQUIRE) || __atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE))
		return;
	__atomic_store_n(&last, t, __ATOMIC_RELAXED);
	// (Every process's state and parent, from /proc: this kernel has no list of a process's children there.)
	// (opened as the program would, through the emulation: the container's own /proc, where process IDs are the
	// container's. Linux's "/proc" from here is the one outside, with other numbers and launchd not process 1.)
	long open_directory[9] = { (long) "/proc", 0x100000 /* O_DIRECTORY, Darwin's */ };
	long directory = bsd(5, open_directory);
	char entries[8192];
	for (long length; directory >= 0 && (length = linux_syscall(directory, (long) entries, sizeof(entries), 0, 0, 0, 61 /* getdents64 */)) > 0; )
		for (long at = 0; at < length; )
		{
			// (a record: the inode and an offset, 8 bytes each, its length in 2, the type, then the name)
			const char* name = entries + at + 19;
			at += *(const uint16_t*) (entries + at + 16);
			long pid = 0;
			for (const char* c = name; *c >= '0' && *c <= '9'; c++)
				pid = pid * 10 + (*c - '0');
			if (name[0] < '1' || name[0] > '9' || pid <= 1 || pid >= PROCESS_IDS)
				continue;
			char path[40] = "/proc/", stat[512];
			int k = 6;
			for (const char* c = name; *c >= '0' && *c <= '9' && k < 30; c++)
				path[k++] = *c;
			memcpy(path + k, "/stat", 6);
			long open_stat[9] = { (long) path, 0 /* O_RDONLY */ };
			long fd = bsd(5, open_stat);
			long got = fd >= 0 ? linux_syscall(fd, (long) stat, sizeof(stat) - 1, 0, 0, 0, 63 /* read */) : 0;
			if (fd >= 0)
			{
				long close_stat[9] = { fd };
				bsd(6, close_stat);
			}
			// ("ID (name) state parent ...": the name may hold parentheses of its own, so from its last one)
			long end = got;
			while (end > 0 && stat[end - 1] != ')')
				end--;
			if (end > 0 && end + 4 < got && stat[end] == ' ' && stat[end + 1] == 'Z' && stat[end + 2] == ' ' && stat[end + 3] == '1' && stat[end + 4] == ' ')
			{
				// launchd's own child, by its start too: launchd waits for that one itself. (One it is starting just
				// now has no note yet, and may have ended already: left for the next time.)
				if (__atomic_load_n(&launchd_starting, __ATOMIC_ACQUIRE))
					break;
				uint32_t noted = __atomic_load_n(&launchd_started[pid], __ATOMIC_RELAXED);
				unsigned long long start = 0;
				long parent;
				if (noted && (noted == START_UNKNOWN || !process_start(pid, &start, &parent) || (uint32_t) start == noted))
					continue;
				linux_syscall(pid, 0, 1 /* WNOHANG */, 0, 0, 0, 260 /* wait4 */);
			}
		}
	if (directory >= 0)
	{
		long close_directory[9] = { directory };
		bsd(6, close_directory);
	}
	__atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

// ---------------------------------------------------------------------------------------------------------------------
// The container of a process in a sandbox: its path, which it gives with its profile (the Sandbox policy's calls 0 and
// 1) and which others ask for (call 4: cfprefsd, to know whose container an app's settings belong in, and the process
// itself). Kept in a file for each such process, named by its number and its start, so that a number used again
// is not taken for it; it goes when the process exits. As on a Mac, a process's children are in its sandbox too.

// a process's start and its parent, from the container's /proc (bsd: Linux's own is the one outside, see reap_orphans)
static bool process_start(long pid, unsigned long long* start, long* parent)
{
	char path[40], stat[1024];
	snprintf(path, sizeof(path), "/proc/%ld/stat", pid);
	long open_stat[9] = { (long) path, 0 /* O_RDONLY */ };
	long fd = bsd(5, open_stat);
	if (fd < 0)
		return false;
	long got = linux_syscall(fd, (long) stat, sizeof(stat) - 1, 0, 0, 0, 63 /* read */);
	long close_stat[9] = { fd };
	bsd(6, close_stat);
	if (got <= 0)
		return false;
	stat[got] = 0;
	// ("ID (name) state parent ...", the start the 20th word after the name, which may hold parentheses and spaces)
	const char* at = strrchr(stat, ')');
	unsigned long long words[21] = { 0 };
	int n = 0;
	for (at = at ? at + 1 : ""; *at && n < 21; n++)
	{
		while (*at == ' ')
			at++;
		for (; *at && *at != ' '; at++)
			if (*at >= '0' && *at <= '9')
				words[n] = words[n] * 10 + (*at - '0');
	}
	*parent = (long) words[1];
	*start = words[19];
	return n > 19;
}

static bool container_file(long pid, char* file, size_t room, long* parent)
{
	unsigned long long start;
	if (!process_start(pid, &start, parent))
		return false;
	snprintf(file, room, "/dev/shm/applehost-container-%ld-%llu", pid, start);
	return true;
}

static void keep_container(const char* container, size_t length)
{
	char file[96];
	long parent;
	if (!container_file(getpid(), file, sizeof(file), &parent))
		return;
	long fd = linux_syscall(-100, (long) file, 02001101 /* write, create, truncate, close on exec */, 0644, 0, 0, 56 /* openat */);
	if (fd < 0)
		return;
	if (container && length)
		linux_syscall(fd, (long) container, length, 0, 0, 0, 64 /* write */);
	linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
}

static void drop_container(void)
{
	char file[96];
	long parent;
	if (container_file(getpid(), file, sizeof(file), &parent))
		linux_syscall(-100, (long) file, 0, 0, 0, 0, 35 /* unlinkat */);
}

// its length without the 0 at its end; 0 when the process has none, -1 when it is in no sandbox at all
static long container_of(long pid, char* container, size_t room)
{
	for (int up = 0; up < 16 && pid > 1; up++)
	{
		char file[96];
		long parent;
		if (!container_file(pid, file, sizeof(file), &parent))
			return -1;
		long fd = linux_syscall(-100, (long) file, 02000000 /* read, close on exec */, 0, 0, 0, 56 /* openat */);
		if (fd >= 0)
		{
			long got = linux_syscall(fd, (long) container, room - 1, 0, 0, 0, 63 /* read */);
			linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
			container[got > 0 ? got : 0] = 0;
			return got > 0 ? got : 0; // (a profile without a container: none)
		}
		pid = parent;
	}
	return -1;
}

static int event_sockets[8], event_socket_count;

// ---------------------------------------------------------------------------------------------------------------------
// Quarantine: the flag (the extended attribute com.apple.quarantine) that files get from a program that has one of its
// own or is in the App Sandbox, and what a flagged program may do. The rules are those measured on macOS 27.0.1, line by
// line in tools/calls/quarantine-*.mac.txt:
// - A program's own flag (libquarantine's qtn_proc_apply_to_self; an app whose Info.plist asks for it): what it makes
//   gets the flag (1: 0081, 4: 0004), what was there stays as it is. With 2 in its flag nothing gets one by itself, and
//   the program may not write one: libquarantine's calls set one for it, but no approval (0x40). It may take one off.
// - An app in the App Sandbox: whatever it makes, opens to write, renames, links, or changes a mode, a time or an
//   attribute of gets 0086, and it cannot take that off. A file that has a flag keeps it, with 4 added (0083: 0087).
// - A program that asks for another flag of its own once it has 2 keeps the 2.
// - A library that is flagged and not approved (0x40) isn't loaded: a Mac asks the person, and the program waits.
// - The program's children and what it becomes by exec have the flag too: passed on in a variable of the environment,
//   which the next program's applehost takes out again (as an audit session's is: audit_spawn).
#define QUARANTINE_VARIABLE "APPLEHOST_QUARANTINE="
#define QUARANTINE_NAME "com.apple.quarantine"
static struct { uint32_t flags; bool sandboxed; char agent[256]; } quarantine; // (flags 0: none, and nothing here costs anything)

// (what macOS' kernel does by itself: a read-only file's owner may make one, and the flag is put on it all the same)
static long as_the_kernel(long nr, long* a)
{
	return ((call9) kernel->bsd_table[nr])(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
}

static void quarantine_inherit(const char* given) // ("flags;1 in the App Sandbox;agent")
{
	char* end;
	quarantine.flags = (uint32_t) strtoull(given, &end, 16);
	quarantine.sandboxed = *end == ';' && end[1] == '1';
	const char* agent = *end == ';' ? strchr(end + 1, ';') : NULL;
	snprintf(quarantine.agent, sizeof(quarantine.agent), "%s", agent ? agent + 1 : "");
}

// This program is in the App Sandbox from now on: its name is what its files' flags name
static void quarantine_sandbox(void)
{
	char path[1024];
	const char* name = program_of(getpid(), path, sizeof(path)) ? strrchr(path, '/') : NULL;
	snprintf(quarantine.agent, sizeof(quarantine.agent), "%s", name ? name + 1 : "");
	quarantine.sandboxed = true;
	__atomic_store_n(&quarantine.flags, quarantine.flags | 2, __ATOMIC_RELEASE);
}

// a path of an ...at call as one for a call without a directory: the path itself, or the directory's with it
static const char* path_at(long directory, const char* path, char* room, size_t size)
{
	if (!path || path[0] == '/' || (int) directory == -2 /* AT_FDCWD */)
		return path;
	char base[1024];
	long get[9] = { directory, 50 /* F_GETPATH */, (long) base };
	if (bsd(92 /* fcntl */, get) < 0)
		return NULL;
	return (size_t) snprintf(room, size, "%s/%s", base, path) < size ? room : NULL;
}

// Flags a file that this program made or changed (fd or path; a link itself, not what it leads to, where `itself`). A
// second name for a file (linked) flags none that has no flag, but takes an approval away.
static void quarantine_put(long fd, const char* path, bool itself, bool folder, bool linked)
{
	char value[320], had[256];
	long look[9] = { fd >= 0 ? fd : (long) path, (long) QUARANTINE_NAME, (long) had, sizeof(had) - 1, 0, fd < 0 && itself ? 1 /* XATTR_NOFOLLOW */ : 0 };
	long was = quarantine.sandboxed ? as_the_kernel(fd >= 0 ? 235 /* fgetxattr */ : 234 /* getxattr */, look) : -1;
	// (a folder's says no time)
	uint32_t flags = quarantine.sandboxed ? 0x86 : (quarantine.flags & 1) ? 0x80 | quarantine.flags : quarantine.flags;
	struct { long seconds, nanoseconds; } now = { 0, 0 };
	if (!folder)
		linux_syscall(0 /* CLOCK_REALTIME */, (long) &now, 0, 0, 0, 0, 113 /* clock_gettime */);
	int length = snprintf(value, sizeof(value), "%04x;%08lx;%s;", flags, now.seconds, quarantine.agent);
	if (was <= 0 && linked)
		return;
	if (was > 0)
	{
		had[was] = 0;
		char* rest;
		flags = (uint32_t) strtoull(had, &rest, 16);
		uint32_t then = (linked ? flags & ~0x40u : flags) | 4;
		if (flags == then)
			return;
		length = snprintf(value, sizeof(value), "%04x%s", then, rest);
	}
	long put[9] = { fd >= 0 ? fd : (long) path, (long) QUARANTINE_NAME, (long) value, length, 0, fd < 0 && itself ? 1 /* XATTR_NOFOLLOW */ : 0 };
	long ret = as_the_kernel(fd >= 0 ? 237 /* fsetxattr */ : 236 /* setxattr */, put);
	if (ret < 0 && verbose)
		LOG("applehost[%d]: no quarantine flag for %s (%ld): %ld\n", trace_pid, path ? path : "a descriptor", fd, ret);
}

static bool there(const char* path)
{
	uint8_t about[256];
	long look[9] = { (long) path, (long) about };
	return path && as_the_kernel(340 /* lstat64 */, look) == 0;
}

// What a call that makes or changes a file is about, asked before it is made. kind 0: none of those.
enum { QUARANTINE_OPENED = 1, QUARANTINE_MADE, QUARANTINE_FOLDER, QUARANTINE_CHANGED, QUARANTINE_CHANGED_FD, QUARANTINE_LINKED };
struct quarantine_call { int kind; bool new, itself; const char* path; char room[2048]; };
static void quarantine_before(long nr, const long* args, struct quarantine_call* call)
{
	const char* path = NULL;
	long flags = 0;
	call->kind = 0;
	call->itself = true;
	switch (nr)
	{
	case 5: case 398: case 277: // open, open_nocancel, open_extended
	case 216: // open_dprotected_np
		path = (const char*) args[0], flags = args[1], call->kind = QUARANTINE_OPENED;
		break;
	case 463: case 464: // openat, openat_nocancel
		path = path_at(args[0], (const char*) args[1], call->room, sizeof(call->room)), flags = args[2], call->kind = QUARANTINE_OPENED;
		break;
	case 441: // guarded_open_np(path, guard, its flags, flags)
		path = (const char*) args[0], flags = args[3], call->kind = QUARANTINE_OPENED;
		break;
	case 136: case 292: path = (const char*) args[0], call->kind = QUARANTINE_FOLDER; break; // mkdir, mkdir_extended
	case 475: path = path_at(args[0], (const char*) args[1], call->room, sizeof(call->room)), call->kind = QUARANTINE_FOLDER; break; // mkdirat
	case 132: case 291: case 14: path = (const char*) args[0], call->kind = QUARANTINE_MADE; break; // mkfifo, mkfifo_extended, mknod
	case 57: path = (const char*) args[1], call->kind = QUARANTINE_MADE; break; // symlink
	case 474: path = path_at(args[1], (const char*) args[2], call->room, sizeof(call->room)), call->kind = QUARANTINE_MADE; break; // symlinkat
	case 462: path = path_at(args[2], (const char*) args[3], call->room, sizeof(call->room)), call->kind = QUARANTINE_MADE; break; // clonefileat
	case 517: path = path_at(args[1], (const char*) args[2], call->room, sizeof(call->room)), call->kind = QUARANTINE_MADE; break; // fclonefileat
	case 9: case 128: path = (const char*) args[1], call->kind = nr == 9 ? QUARANTINE_LINKED : QUARANTINE_CHANGED; break; // link, rename
	case 471: case 465: case 488: path = path_at(args[2], (const char*) args[3], call->room, sizeof(call->room)), call->kind = nr == 471 ? QUARANTINE_LINKED : QUARANTINE_CHANGED; break; // linkat, renameat, renameatx_np
	case 15: case 282: case 200: case 138: case 34: case 236: case 238: // chmod, chmod_extended, truncate, utimes, chflags, setxattr, removexattr
		path = (const char*) args[0], call->kind = QUARANTINE_CHANGED, call->itself = false;
		break;
	case 104: // bind: a Unix socket's file (its address: the length, the family, the path)
		if (args[1] && args[2] > 2 && args[2] < 256 && ((const uint8_t*) args[1])[1] == 1 /* AF_UNIX */)
		{
			memcpy(call->room, (const char*) args[1] + 2, args[2] - 2);
			call->room[args[2] - 2] = 0;
			path = call->room, call->kind = QUARANTINE_MADE;
		}
		break;
	case 467: path = path_at(args[0], (const char*) args[1], call->room, sizeof(call->room)), call->kind = QUARANTINE_CHANGED, call->itself = false; break; // fchmodat
	case 124: case 283: case 139: case 35: case 237: case 239: call->kind = QUARANTINE_CHANGED_FD; break; // fchmod, fchmod_extended, futimes, fchflags, fsetxattr, fremovexattr
	}
	call->path = path;
	if (call->kind == QUARANTINE_OPENED)
	{
		call->new = (flags & 0x200 /* O_CREAT */) && ((flags & 0x800 /* O_EXCL */) || !there(path));
		if (!call->new && !(quarantine.sandboxed && (flags & 3)))
			call->kind = 0;
	}
	else if (call->kind >= QUARANTINE_CHANGED && !quarantine.sandboxed)
		call->kind = 0;
}

static void quarantine_after(const long* args, long ret, const struct quarantine_call* call)
{
	if (ret < 0 || !call->kind || (!quarantine.sandboxed && (quarantine.flags & 2)))
		return;
	bool folder = call->kind == QUARANTINE_FOLDER;
	if (call->kind >= QUARANTINE_CHANGED)
	{
		uint8_t about[256]; // (struct stat64: the mode is at +4)
		long look[9] = { call->kind == QUARANTINE_CHANGED_FD ? args[0] : (long) call->path, (long) about };
		if (as_the_kernel(call->kind == QUARANTINE_CHANGED_FD ? 339 /* fstat64 */ : call->itself ? 340 /* lstat64 */ : 338 /* stat64 */, look) == 0)
			folder = (*(uint16_t*) (about + 4) & 0170000) == 0040000;
	}
	if (call->kind == QUARANTINE_OPENED)
		quarantine_put(ret, call->path, false, false, false);
	else if (call->kind == QUARANTINE_CHANGED_FD)
		quarantine_put(args[0], NULL, false, folder, false);
	else if (call->path)
		quarantine_put(-1, call->path, call->itself, folder, call->kind == QUARANTINE_LINKED);
}

// What a flag that a program sets with libquarantine's calls becomes (the text after "q/"), where `had` is the one that is there
// ("": none): its length in `changed`. A program with a flag of its own puts its own name and the time, whatever it asks for (copyfile
// hands on the flag of what it copies). With 2, under which it may not write a flag otherwise, it can't approve a file, nor take
// a 2 away (or a 4: not measured).
static long quarantine_set(const char* asked, const char* had, char* changed, size_t room)
{
	char* rest;
	uint32_t flags = (uint32_t) strtoull(asked, &rest, 16) | 0x80; // (a flag set this way always has it)
	long length;
	if (quarantine.flags)
	{
		for (int fields = 0; *rest && fields < 3; rest += fields < 3) // (past the time and the name)
			fields += *rest == ';';
		if (quarantine.flags & 2)
			flags = (flags & ~0x40u) | ((uint32_t) strtoull(had, NULL, 16) & 6) | (quarantine.sandboxed ? 0x86 : 0);
		struct { long seconds, nanoseconds; } now = { 0, 0 };
		linux_syscall(0 /* CLOCK_REALTIME */, (long) &now, 0, 0, 0, 0, 113 /* clock_gettime */);
		length = snprintf(changed, room, "%04x;%08lx;%s%.40s", flags, now.seconds, quarantine.agent, *rest ? rest : ";");
	}
	else
		length = snprintf(changed, room, "%04x%s", flags, rest);
	return length < (long) room ? length : (long) room - 1;
}

// The blocks of the attached disk images (iokitd's, helper/disk/disk_device.h in libsystem_kernel). An image's flag is kept with them.
#define DISK_FILES "/private/var/db/juicebox-disks/"
#define DISK_FLAG "com.apple.quarantine"

// Whether a call for an extended attribute (by path, or by descriptor) is about one of them, by whatever name
static bool about_a_disk(long nr, const long* args)
{
	long folder[9] = { (long) DISK_FILES, 0x1100000 /* O_DIRECTORY, O_CLOEXEC */ };
	int directory = (int) as_the_kernel(5 /* open */, folder);
	if (directory < 0)
		return directory != -2 /* ENOENT: no image is attached */;
	uint8_t file[256], disk[256]; // (struct stat64: the device is at +0, the file's number at +8)
	const bool by_path = nr == 236 || nr == 238;
	long look[9] = { args[0], (long) file };
	bool found = false;
	if (as_the_kernel(by_path ? 338 /* stat64 */ : 339 /* fstat64 */, look) == 0)
	{
		uint64_t entries[128]; // (struct linux_dirent64: the entry's length is at +16, its name at +19)
		for (long length; !found && (length = linux_syscall(directory, (long) entries, sizeof(entries), 0, 0, 0, 61 /* getdents64 */)) > 0; )
			for (const uint8_t* entry = (const uint8_t*) entries; !found && entry < (const uint8_t*) entries + length; entry += *(const uint16_t*) (entry + 16))
			{
				char path[sizeof(DISK_FILES) + 256];
				snprintf(path, sizeof(path), DISK_FILES "%s", (const char*) entry + 19);
				long one[9] = { (long) path, (long) disk };
				found = as_the_kernel(340 /* lstat64 */, one) == 0 && memcmp(file, disk, 4) == 0 && memcmp(file + 8, disk + 8, 8) == 0;
			}
	}
	linux_syscall(directory, 0, 0, 0, 0, 0, 57 /* close */);
	return found;
}

// May this process set (or take off) a file's flag with the calls for extended attributes? 0, or the error.
static long quarantine_refuses(long nr, const long* args)
{
	const char* name = (const char*) args[1];
	if (!(quarantine.flags & 2) || !name || strcmp(name, QUARANTINE_NAME) != 0)
		return 0;
	if ((nr == 238 || nr == 239) && !quarantine.sandboxed && !about_a_disk(nr, args)) // (with a 2 of its own alone it may take one off, though not set one)
		return 0;
	if (nr == 238 || nr == 239) // (a flag that isn't there is said to be missing)
	{
		long look[9] = { args[0], args[1], 0, 0, 0, nr == 238 ? args[2] : 0 };
		long has = bsd(nr == 238 ? 234 /* getxattr */ : 235 /* fgetxattr */, look);
		if (has < 0)
			return has;
	}
	return -1; // EPERM
}

// The flag of an attached disk image, which holds for all files of its volume that have none of their own. It is kept with the
// disk's blocks, and so gone with the disk. By a path, or a descriptor if
// it is NULL. Its text into `text`, if there is one: its length, or an error as the kernel says it (-93, ENOATTR: none).
struct volume { uint32_t head[14], owner, type, flags, subtype; char kind[16], on[1024], from[1024]; uint32_t rest[8]; }; // (struct statfs64)
_Static_assert(sizeof(struct volume) == 2168, "struct statfs64");

static bool volume_of(const char* path, int fd, struct volume* v, char blocks[64])
{
	long there[9] = { (long) DISK_FILES, 0 };
	if (as_the_kernel(33 /* access */, there) < 0) // (no image is attached: nearly always)
		return false;
	long look[9] = { path ? (long) path : fd, (long) v };
	if (as_the_kernel(path ? 345 /* statfs64 */ : 346 /* fstatfs64 */, look) != 0)
		return false;
	if (strcmp(v->kind, "nullfs") == 0) // (the view of an app that its first start is from: what it views may be on an image)
	{
		char viewed[sizeof(v->from)];
		memcpy(viewed, v->from, sizeof(viewed));
		long again[9] = { (long) viewed, (long) v };
		if (as_the_kernel(345 /* statfs64 */, again) != 0)
			return false;
	}
	if (strcmp(v->kind, "hfs") != 0 || strncmp(v->from, "/dev/disk", 9) != 0)
		return false;
	return snprintf(blocks, 64, DISK_FILES "%s", v->from + 5) < 64 && !strchr(v->from + 5, '/');
}

static long volume_flag(const char* path, int fd, char* text, size_t room)
{
	struct volume v;
	char blocks[64];
	if (!volume_of(path, fd, &v, blocks))
		return -93;
	long flag[9] = { (long) blocks, (long) DISK_FLAG, (long) text, room, 0, 0 };
	long length = as_the_kernel(234 /* getxattr */, flag);
	return length > 0 ? length : -93;
}

// A file's flag as a number (its first field), or that of the disk image it is on; -1: it has none.
static long quarantine_of(const char* path)
{
	char value[320];
	long look[9] = { (long) path, (long) QUARANTINE_NAME, (long) value, sizeof(value) - 1 };
	long length = as_the_kernel(234 /* getxattr */, look);
	if (length < 0)
		length = volume_flag(path, -1, value, sizeof(value) - 1);
	if (length < 0)
		return -1;
	value[length] = 0;
	return (long) strtoull(value, NULL, 16);
}

// Starting a program (execve, posix_spawn): one flagged with 4 is refused, approved or not (libquarantine's "hard" one:
// what a sandboxed app has written). The others are held as they start (quarantine_hold).
static bool quarantine_refuses_program(const char* path)
{
	long flags = path ? quarantine_of(path) : -1;
	if (flags < 0 || !(flags & 4))
		return false;
	last_words("process %ld may not start %s: it is quarantined (%04lx), as on a Mac\n", linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), path, flags);
	return true;
}

static bool file_path(int fd, char path[1024]);

// The outermost bundle a file is in, or false: a folder whose name ends in .app, or one with any other ending that has a
// Contents/MacOS or an Info.plist where an app, a flat bundle or a framework has it.
static bool outermost_bundle(const char* file, char bundle[1072])
{
	static const char* const inside[] = { "/Contents/MacOS", "/Contents/Info.plist", "/Info.plist", "/Versions/Current/Resources/Info.plist" };
	for (const char *name = file, *end; *name == '/' && (end = strchr(name + 1, '/')); name = end)
	{
		const char* ending = end;
		while (ending > name && *ending != '.')
			ending--;
		size_t length = end - file;
		if (ending <= name + 1 || ending + 1 == end || length >= 1024)
			continue;
		memcpy(bundle, file, length);
		bundle[length] = 0;
		if (end - ending == 4 && (ending[1] | 32) == 'a' && (ending[2] | 32) == 'p' && (ending[3] | 32) == 'p')
			return true;
		for (unsigned i = 0; i < sizeof(inside) / sizeof(inside[0]); i++)
		{
			memcpy(bundle + length, inside[i], strlen(inside[i]) + 1);
			long look[9] = { (long) bundle, 0 };
			bool there = as_the_kernel(33 /* access */, look) == 0;
			bundle[length] = 0;
			if (there)
				return true;
		}
	}
	return false;
}

// The program that starts here is quarantined and nobody has approved it (0x40): macOS asks the person first, and until
// somebody has answered the process is there and its code hasn't run. Nobody answers here. The flag that counts is the
// outermost bundle's, however the program was started, and the program's own only outside any (tools/calls/quarantine-bundle.sh).
static void quarantine_hold(int fd, const char* path)
{
	char file[1024], bundle[1072];
	const char* what = file_path(fd, file) ? file : path;
	if (outermost_bundle(what, bundle))
		what = bundle;
	long flags = quarantine_of(what);
	if (flags < 0 || (flags & 0x40))
		return;
	last_words("process %ld waits and does not run: %s is quarantined (%04lx) and nobody has approved it; a Mac asks the person\n",
		linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), what, flags);
	for (;;)
		linux_syscall(0, 0, 0, 0, 0, 0, 73 /* ppoll: until a signal ends it */);
}

// ---------------------------------------------------------------------------------------------------------------------
// Code signatures, as a Mac's kernel enforces them when a program starts and a library is loaded (tools/calls/signatures.sh): a
// file without one doesn't run, and neither does a program that asks for an entitlement it may not have; one whose
// pages were changed runs until it touches such a page. The system's own files are left out: on a Mac they are sealed.
// Who signed is codesign's and Gatekeeper's to say, as on a Mac.
#include "code-signatures.h"

struct signature { bool mach_o, present, apple, apples_tool, tied; uint32_t flags, team; uint32_t page_size, bad_count; uint64_t* bad; }; // (bad: from the file's start)

// The files looked at that are in order, for all processes of this boot, by what Linux says of them (their number, size and times:
// a file that is written to has another time): two words an entry, of which the second is the first and the key mixed, so
// that one half written is no entry.
#define SIGNATURES 0x10000
static uint64_t (*signatures_known)[2];

static uint64_t signature_mix(uint64_t v)
{
	v = (v ^ (v >> 32)) * 0xd6e8feb86659fd93ull;
	v = (v ^ (v >> 32)) * 0xd6e8feb86659fd93ull;
	return v ^ (v >> 32);
}

static uint64_t (*signature_table(void))[2]
{
	uint64_t (*table)[2] = __atomic_load_n(&signatures_known, __ATOMIC_ACQUIRE);
	if (table)
		return table;
	long fd = linux_syscall(-100, (long) "/dev/shm/applehost-signatures", 02000102 /* read and write, create, close on exec */, 0600, 0, 0, 56 /* openat */);
	if (fd < 0)
		return NULL;
	if (linux_syscall(fd, SIGNATURES * 16, 0, 0, 0, 0, 46 /* ftruncate */) == 0)
	{
		long at = linux_syscall(0, SIGNATURES * 16, 3 /* read, write */, 1 /* MAP_SHARED */, fd, 0, 222 /* mmap */);
		if (at > 0)
			__atomic_store_n(&signatures_known, (void*) at, __ATOMIC_RELEASE);
	}
	linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
	return __atomic_load_n(&signatures_known, __ATOMIC_ACQUIRE);
}

// One of the files that are the system's on a Mac, on its sealed volume (or juicebox's own)
static bool is_system_file(const char* path)
{
	static const char* const roots[] = { "/System/", "/usr/lib/", "/usr/libexec/", "/usr/bin/", "/usr/sbin/", "/usr/share/", "/bin/", "/sbin/", "/Volumes/SystemRoot/usr/local/libexec/darling/" };
	if (strncmp(path, "/System/Volumes/Data/", 21) == 0)
		return false;
	for (unsigned i = 0; i < sizeof(roots) / sizeof(roots[0]); i++)
		if (strncmp(path, roots[i], strlen(roots[i])) == 0)
			return true;
	return false;
}

static bool file_path(int fd, char path[1024])
{
	long get[9] = { fd, 50 /* F_GETPATH */, (long) path };
	return bsd(92 /* fcntl */, get) >= 0;
}

struct file_key { uint64_t device, inode, size, key; };

static bool file_key(int fd, struct file_key* key)
{
	uint64_t about[32]; // (Linux's struct stat)
	if (linux_syscall(fd, (long) about, 0, 0, 0, 0, 80 /* fstat */) != 0 || ((uint32_t) about[2] & 0170000) != 0100000 /* a file */)
		return false;
	key->device = about[0];
	key->inode = about[1];
	key->size = about[6];
	uint64_t mixed = 0;
	static const char words[] = { 0, 1, 6, 11, 12, 13, 14 }; // (the times it was written to and changed, in seconds and nanoseconds)
	for (unsigned i = 0; i < sizeof(words); i++)
		mixed = signature_mix(mixed ^ about[(int) words[i]]) + i;
	key->key = mixed | 1;
	return true;
}

// The files with changed pages that this process has mapped, and where those pages are in its memory: they have no
// access, and touching one ends the process.
// Without a lock, which a fork's child or a signal's handler could wait for: who adds to a list takes a place in it first,
// and what is there counts when its last word is (`ready`, `to`).
static struct { struct file_key file; struct signature is; uint64_t slice; bool ready; } changed_files[8]; // (slice: where the part that runs here starts)
static unsigned changed_count; // (places taken, also past the last one)
static struct { uint64_t from, to; } changed_pages[1024];
static unsigned changed_page_count;

static const struct signature* changed_file_of(const struct file_key* key)
{
	for (unsigned i = 0; i < __atomic_load_n(&changed_count, __ATOMIC_ACQUIRE) && i < sizeof(changed_files) / sizeof(changed_files[0]); i++)
		if (__atomic_load_n(&changed_files[i].ready, __ATOMIC_ACQUIRE) && changed_files[i].file.device == key->device && changed_files[i].file.inode == key->inode
			&& changed_files[i].file.key == key->key)
			return &changed_files[i].is;
	return NULL;
}

// Whether that is a copy of one of the system's programs that a Mac starts from the system volume alone: its own list says so (the one
// its kernel is given at boot, which LaunchList.swift puts into the root: 24 bytes, of which the last four are the count, then 24 for each
// program, sorted by the hash of its code directory). Which of the list's kinds of programs are tied was measured on macOS 27.0.1.
// Without the list nothing is, and that is said once in a boot.
#define LAUNCH_LIST "/usr/standalone/firmware/system.trustcache"
static bool is_tied_to_the_system(const struct signed_file* is)
{
	int fd = open(LAUNCH_LIST, O_RDONLY | O_CLOEXEC);
	uint32_t head[6], length = signed_big32(is->directory + 4);
	long programs = fd >= 0 ? (lseek(fd, 0, SEEK_END) - 24) / 24 : 0;
	bool tied = false;
	if (programs <= 0 || pread(fd, head, sizeof(head), 0) != sizeof(head) || head[0] != 2 || head[5] != programs)
	{
		long first = linux_syscall(-100, (long) "/dev/shm/applehost-no-launch-list", 02000301 /* write, create, only if new, close on exec */, 0600, 0, 0, 56 /* openat */);
		if (first >= 0)
		{
			linux_syscall(first, 0, 0, 0, 0, 0, 57 /* close */);
			last_words("no " LAUNCH_LIST " that can be read: copies of the system's own programs start, as they don't on a Mac\n");
		}
		if (fd >= 0)
			close(fd);
		return false;
	}
	uint8_t hash[32], entry[24];
	signed_hash(is->directory[37], is->directory, length, hash);
	for (long low = 0, high = programs; low < high; )
	{
		long middle = low + (high - low) / 2;
		if (pread(fd, entry, sizeof(entry), 24 + 24 * middle) != sizeof(entry))
			break;
		int order = memcmp(hash, entry, 20);
		if (order == 0)
		{
			// (the kinds that ask for the place)
			static const uint32_t kinds = 1u << 1 | 1u << 2 | 1u << 3 | 1u << 8 | 1u << 10 | 1u << 11 | 1u << 12 | 1u << 14 | 1u << 15 | 1u << 19 | 1u << 20;
			tied = entry[22] < 32 && (kinds >> entry[22] & 1);
			break;
		}
		if (order < 0)
			high = middle;
		else
			low = middle + 1;
	}
	close(fd);
	return tied;
}

// The file's signature, with every page looked at once. False: it can't be read (nothing is said about it).
static bool signature_of(int fd, struct signature* is)
{
	struct file_key key;
	memset(is, 0, sizeof(*is));
	if (!file_key(fd, &key) || !key.size)
		return false;
	const struct signature* changed = changed_file_of(&key);
	if (changed)
	{
		*is = *changed;
		return true;
	}
	uint64_t (*table)[2] = signature_table();
	uint64_t place = signature_mix(key.key);
	for (unsigned i = 0; table && i < 4; i++)
	{
		uint64_t* entry = table[(place + i) % SIGNATURES];
		uint64_t value = __atomic_load_n(&entry[0], __ATOMIC_RELAXED), mixed = __atomic_load_n(&entry[1], __ATOMIC_RELAXED);
		if (!value || (mixed ^ signature_mix(value)) != key.key)
			continue;
		is->mach_o = value & 1;
		is->present = value & 2;
		is->apple = value & 4;
		is->tied = value & 0x10;
		is->apples_tool = value & 0x20;
		is->team = (uint32_t) (value >> 8) & 0xffffff;
		is->flags = (uint32_t) (value >> 32);
		return true;
	}
	uint64_t slice = slice_offset(fd);
	if (slice >= key.size)
		return false;
	uint64_t size = key.size - slice;
	const uint8_t* file = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, (off_t) slice);
	if (file == MAP_FAILED)
		return false;
	struct signed_file of;
	is->mach_o = signed_file_read(file, size, true, NULL, 0, &of);
	is->present = of.present;
	is->apples_tool = of.present && signed_by_apple(&of); // (with a team's name: Xcode's)
	is->apple = is->apples_tool && !(of.team && *of.team);
	is->tied = of.present && is_tied_to_the_system(&of);
	is->flags = of.flags;
	uint64_t team = 0;
	for (const char* p = of.signature ? of.team : NULL; p && *p; p++)
		team = signature_mix(team ^ (uint8_t) *p) | 1;
	is->team = (uint32_t) team & 0xffffff;
	if (of.bad_count)
	{
		uint64_t* bad = mmap(NULL, of.bad_count * 8, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
		if (bad == MAP_FAILED)
		{
			munmap((void*) file, size);
			return false;
		}
		struct signed_file again;
		signed_file_read(file, size, true, bad, of.bad_count, &again);
		is->bad = bad;
		is->bad_count = again.bad_count < of.bad_count ? again.bad_count : of.bad_count;
		is->page_size = of.page_size;
		for (uint32_t i = 0; i < is->bad_count; i++)
			bad[i] += slice;
	}
	munmap((void*) file, size);
	struct file_key after;
	if (table && !of.bad_count && file_key(fd, &after) && after.key == key.key)
	{
		uint64_t value = (is->mach_o ? 1 : 0) | (is->present ? 2 : 0) | (is->apple ? 4 : 0) | 8 | (is->tied ? 0x10 : 0) | (is->apples_tool ? 0x20 : 0) | (uint64_t) is->team << 8 | (uint64_t) is->flags << 32;
		unsigned i = 0;
		while (i < 3 && __atomic_load_n(&table[(place + i) % SIGNATURES][0], __ATOMIC_RELAXED))
			i++;
		__atomic_store_n(&table[(place + i) % SIGNATURES][1], key.key ^ signature_mix(value), __ATOMIC_RELAXED);
		__atomic_store_n(&table[(place + i) % SIGNATURES][0], value, __ATOMIC_RELAXED);
	}
	return true;
}

static void signature_kill(const char* format, const char* what, const char* detail, int length) __attribute__((noreturn));
static void signature_kill(const char* format, const char* what, const char* detail, int length)
{
	char why[400];
	snprintf(why, sizeof(why), format, what, length, detail);
	long pid = linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */);
	last_words("process %ld is ended, as on a Mac: %s\n", pid, why);
	for (;;)
	{
		linux_syscall(pid, 9 /* SIGKILL */, 0, 0, 0, 0, 129 /* kill */);
		linux_syscall(0, 0, 0, 0, 0, 0, 73 /* ppoll */);
	}
}

static void changed_fault(int sig, void* info, void* uc);
static struct linux_sigaction previous_fault[32];

// (in front of whatever handles the signal now; put there again when the program sets it to the default)
static void changed_pages_watch(void)
{
	static const int signals[] = { 7, 11 }; // Linux's SIGBUS, SIGSEGV
	for (int i = 0; i < 2; i++)
	{
		struct linux_sigaction now;
		if (linux_syscall(signals[i], 0, (long) &now, 8, 0, 0, LINUX_NR_rt_sigaction) != 0 || now.handler == changed_fault)
			continue;
		struct linux_sigaction ours = { .handler = changed_fault, .flags = LINUX_SA_SIGINFO | 0x08000000 /* SA_ONSTACK */ };
		if (linux_syscall(signals[i], (long) &ours, (long) &now, 8, 0, 0, LINUX_NR_rt_sigaction) == 0)
			previous_fault[signals[i]] = now;
	}
}

static unsigned changed_pages_there(void)
{
	const unsigned most = sizeof(changed_pages) / sizeof(changed_pages[0]), taken = __atomic_load_n(&changed_page_count, __ATOMIC_ACQUIRE);
	return taken < most ? taken : most;
}

static bool is_changed_page(uint64_t address)
{
	for (unsigned i = 0; i < changed_pages_there(); i++)
		if (address < __atomic_load_n(&changed_pages[i].to, __ATOMIC_ACQUIRE) && address >= changed_pages[i].from)
			return true;
	return false;
}

static void changed_page_touched(uint64_t address)
{
	char at[32];
	snprintf(at, sizeof(at), "0x%llx", (unsigned long long) address);
	signature_kill("a page that isn't as it was signed, %s%.*s", "at ", at, (int) strlen(at));
}

static void changed_fault(int sig, void* info, void* uc)
{
	uint64_t tp = get_tp();
	struct thread_entry* t = thread_entry(linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid), false);
	bool apple = t && t->native_tp && tp != t->native_tp;
	if (apple)
		set_tp(t->native_tp);
	if (is_changed_page(MCONTEXT(uc)->fault_address))
		changed_page_touched(MCONTEXT(uc)->fault_address);
	// (another fault: whoever was there before is next, and later ones come through signal_enter)
	linux_syscall(sig, (long) &previous_fault[sig], 0, 8, 0, 0, LINUX_NR_rt_sigaction);
	if (apple)
		set_tp(tp);
}

static void changed_pages_add(uint64_t from, uint64_t to)
{
	unsigned n = __atomic_fetch_add(&changed_page_count, 1, __ATOMIC_ACQ_REL);
	if (n < sizeof(changed_pages) / sizeof(changed_pages[0])) // (without a place: no access either, and the program ends by the fault's own signal)
	{
		changed_pages[n].from = from;
		__atomic_store_n(&changed_pages[n].to, to, __ATOMIC_RELEASE);
	}
	linux_syscall(from, to - from, 0 /* PROT_NONE */, 0, 0, 0, LINUX_NR_mprotect);
}

// `length` bytes of the file, from `offset`, are at `at`: the changed ones among them lose all access.
static void changed_pages_close(const struct signature* is, uint64_t at, uint64_t length, uint64_t offset)
{
	uint64_t run_from = 0, run_to = 0; // (pages that follow each other take one place)
	for (uint32_t i = 0; i < is->bad_count; i++)
	{
		uint64_t from = is->bad[i], to = is->page_size ? from + is->page_size : ~0ull;
		if (to <= offset || from >= offset + length)
			continue;
		from = at + (from > offset ? from - offset : 0);
		to = to - offset < length ? at + (to - offset) : at + length;
		from &= ~(HOST_PAGE - 1);
		to = (to + HOST_PAGE - 1) & ~(HOST_PAGE - 1);
		if (!run_to)
			changed_pages_watch();
		if (run_to && from > run_to)
			changed_pages_add(run_from, run_to);
		if (!run_to || from > run_to)
			run_from = from;
		run_to = to;
	}
	if (run_to)
		changed_pages_add(run_from, run_to);
}

// Memory has a new protection, or something else is there now: the changed pages in it stay closed, or are none any more.
static void changed_pages_again(uint64_t at, uint64_t length, bool gone)
{
	for (unsigned i = 0; i < changed_pages_there(); i++)
	{
		uint64_t from = changed_pages[i].from > at ? changed_pages[i].from : at, to = changed_pages[i].to < at + length ? changed_pages[i].to : at + length;
		if (from >= to)
			continue;
		if (!gone)
			linux_syscall(from, to - from, 0 /* PROT_NONE */, 0, 0, 0, LINUX_NR_mprotect);
		else if (from == changed_pages[i].from)
			changed_pages[i].from = to;
		else
			changed_pages[i].to = from;
	}
}

static const struct signature* changed_file(int fd)
{
	struct file_key key;
	return changed_count && file_key(fd, &key) ? changed_file_of(&key) : NULL;
}

// (two threads that come with one file at once may both put it there: either is as good)
static const struct signature* changed_file_keep(int fd, const struct signature* is)
{
	struct file_key key;
	if (!file_key(fd, &key))
		return NULL;
	const struct signature* known = changed_file_of(&key);
	if (known)
		return known;
	unsigned n = __atomic_fetch_add(&changed_count, 1, __ATOMIC_ACQ_REL);
	if (n >= sizeof(changed_files) / sizeof(changed_files[0]))
		return NULL;
	changed_files[n].file = key;
	changed_files[n].is = *is;
	changed_files[n].slice = slice_offset(fd);
	__atomic_store_n(&changed_files[n].ready, true, __ATOMIC_RELEASE);
	return &changed_files[n].is;
}

// The program's own changed pages, in its segments as they were mapped at its start
static void changed_program_close(const struct mach_header_64* program)
{
	const struct load_command* lc = (const struct load_command*) (program + 1);
	uint64_t slice = changed_files[0].slice;
	for (uint32_t i = 0; i < program->ncmds; i++, lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
	{
		const struct segment_command_64* seg = (const struct segment_command_64*) lc;
		// (a program is mapped where it was linked for)
		if (lc->cmd == LC_SEGMENT_64 && seg->filesize)
			changed_pages_close(&changed_files[0].is, seg->vmaddr, seg->filesize, slice + seg->fileoff);
	}
}

static struct signature program_signature;

// The program that starts here: its signature, and what it asks for. Said and ended here if a Mac wouldn't run it.
static void signature_check_program(int fd, const char* given)
{
	char path[1024];
	if (!file_path(fd, path))
		snprintf(path, sizeof(path), "%s", given);
	struct signature is;
	if (is_system_file(path) || !signature_of(fd, &is) || !is.mach_o)
		return;
	if (!is.present)
		signature_kill("%s has no code signature%.*s", path, "", 0);
	if (is.tied)
		signature_kill("%s is a copy of one of the system's own programs, which start from the system volume alone%.*s", path, "", 0);
	uint64_t slice = slice_offset(fd), size = (uint64_t) lseek(fd, 0, SEEK_END) - slice;
	const uint8_t* file = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, (off_t) slice);
	struct signed_file of;
	if (file != MAP_FAILED && signed_file_read(file, size, false, NULL, 0, &of) && (of.entitlements || of.second_entitlements))
	{
		// (an app's profile is in its Contents)
		char profile_path[1100];
		struct signed_text profile = { NULL, NULL }, refused;
		snprintf(profile_path, sizeof(profile_path), "%s", path);
		char* program = strstr(profile_path, "/Contents/MacOS/");
		for (char* next = program; next && (next = strstr(next + 1, "/Contents/MacOS/")); )
			program = next; // (the innermost)
		long length = 0;
		if (program && of.signature)
		{
			strcpy(program + 10, "embedded.provisionprofile");
			int fd = open(profile_path, O_RDONLY | O_CLOEXEC);
			length = fd >= 0 ? lseek(fd, 0, SEEK_END) : 0;
			const char* text = length > 0 ? mmap(NULL, length, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
			if (text != MAP_FAILED)
				profile = (struct signed_text) { text, text + length };
			if (fd >= 0)
				close(fd);
		}
		char now[32];
		struct { long seconds, nanoseconds; } clock = { 0, 0 };
		linux_syscall(0 /* CLOCK_REALTIME */, (long) &clock, 0, 0, 0, 0, LINUX_NR_clock_gettime);
		signed_time(clock.seconds, now);
		const char* why = "";
		size_t room = SIGNED_ROOM(&of);
		char* list = room ? mmap(NULL, room, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0) : NULL;
		if (signed_entitlement_refused(&of, profile, now, list == MAP_FAILED ? NULL : list, &refused, &why))
		{
			char text[200];
			snprintf(text, sizeof(text), "%.*s, and %s", (int) (refused.to - refused.from < 120 ? refused.to - refused.from : 120), refused.from, why);
			signature_kill("%s asks for the entitlement %.*s", path, text, (int) strlen(text));
		}
		if (room && list != MAP_FAILED)
			munmap(list, room);
		if (profile.from)
			munmap((void*) profile.from, length);
	}
	if (file != MAP_FAILED)
		munmap((void*) file, size);
	if (is.bad_count)
		changed_file_keep(fd, &is);
}

// Does this program take only libraries of the system's and its own team's? (one with the hardened runtime, unless it is
// entitled to others)
static bool program_is_hardened(void)
{
	static int answer;
	if (!answer)
	{
		struct program_said said;
		int fd = program_open(getpid(), &said);
		struct signature is = { 0 };
		if (fd >= 0)
		{
			signature_of(fd, &is);
			close(fd);
		}
		program_signature = is;
		answer = said.unknown || ((is.flags & 0x12000 /* CS_RUNTIME, CS_REQUIRE_LV */) && !entitled("com.apple.security.cs.disable-library-validation")
			&& !entitled("com.apple.private.security.clear-library-validation")) ? 1 : 2;
	}
	return answer == 1;
}

// A file is about to be mapped as code: may it be? (`EPERM`, and dlopen says the library can't be loaded)
static bool signature_allows_library(int fd)
{
	char path[1024] = "?";
	if (file_path(fd, path) && is_system_file(path))
		return true;
	struct signature is;
	if (!signature_of(fd, &is) || !is.mach_o)
		return true;
	long pid = linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */);
	if (!is.present)
	{
		last_words("process %ld may not load %s: it has no code signature, as on a Mac\n", pid, path);
		return false;
	}
	if (program_is_hardened() && !is.apple && !(is.team && is.team == program_signature.team))
	{
		last_words("process %ld may not load %s: the program is hardened and the library not of its team, as on a Mac\n", pid, path);
		return false;
	}
	if (is.bad_count && !changed_file_keep(fd, &is))
		signature_kill("%s isn't as it was signed%.*s", path, "", 0);
	return true;
}

// dyld is about to load a library (it hands the kernel the signature of an open file): one that is flagged and not
// approved is asked about on a Mac, and the program waits for the answer.
static void quarantine_hold_library(int fd)
{
	char value[320];
	long look[9] = { fd, (long) QUARANTINE_NAME, (long) value, sizeof(value) - 1 };
	long length = as_the_kernel(235 /* fgetxattr */, look);
	if (length < 0)
		length = volume_flag(NULL, fd, value, sizeof(value) - 1);
	if (length < 0)
		return;
	value[length] = 0;
	if (strtoull(value, NULL, 16) & 0x40)
		return;
	char path[1024] = "?";
	long get[9] = { fd, 50 /* F_GETPATH */, (long) path };
	bsd(92 /* fcntl */, get);
	last_words("process %ld waits: it loads %s, which is quarantined (%.4s) and nobody has approved; a Mac asks the person\n",
		linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), path, value);
	for (;;)
		linux_syscall(0, 0, 0, 0, 0, 0, 73 /* ppoll: until a signal ends it */);
}

static void unix_syscall(struct linux_mcontext* mc, struct thread_entry* t)
{
	long nr = (int) mc->x[16];
	long args[9];
	memcpy(args, &mc->x[0], 9 * sizeof(long));
	// (asked every time: a process launchd forks is no process 1)
	// (asked of Linux once a thread, not at every call: 400 of the 6,700 Linux calls of a process's start)
	if (!t->pid)
		t->pid = linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */);
	if (nr == 1)
		drop_container(); // (whether or not this program kept it: one it was before an exec may have)
	bool process_one = t->pid == 1;
	if (process_one && nr != 2 && nr != 66 && nr != 244)
		reap_orphans();
	if (process_one && (nr == 2 || nr == 66))
		__atomic_add_fetch(&launchd_starting, 1, __ATOMIC_ACQUIRE);
	if (process_one && nr == 1)
	{
		// process 1 leaves: with it the whole system. Who asked, by the return addresses up its stack.
		char from[256] = "";
		int at = 0;
		uint64_t fp = mc->x[29];
		for (int i = 0; i < 10 && fp > 0x1000 && !(fp & 7) && at < (int) sizeof(from) - 24; i++)
		{
			const uint64_t* frame = (const uint64_t*) fp;
			at += snprintf(from + at, sizeof(from) - at, " 0x%llx", (unsigned long long) (frame[1] & 0x0000ffffffffffffull));
			if (frame[0] <= fp)
				break;
			fp = frame[0];
		}
		last_words("process 1 exits with status %ld, from 0x%llx (lr 0x%llx), called from%s\n", args[0], (unsigned long long) (mc->pc - 4),
			(unsigned long long) (mc->x[30] & 0x0000ffffffffffffull), from);
	}
	if (nr == 0) // syscall(2): the number is the first argument
	{
		nr = args[0];
		memmove(&args[0], &args[1], 8 * sizeof(long));
	}
	if (verbose && !trace_terse)
	{
		// the calls whose first (or, for the -at ones, second) argument is a path, and what is written
		static const short path_first[] = { 5, 10, 12, 15, 16, 33, 34, 56, 57, 58, 59, 132, 136, 137, 188, 190, 220, 221, 338, 340, 345, 398, 0 };
		static const short path_second[] = { 463, 464, 466, 469, 470, 472, 473, 475, 476, 0 };
		const char* path = NULL;
		for (int i = 0; path_first[i]; i++)
			if (path_first[i] == nr)
				path = (const char*) args[0];
		for (int i = 0; path_second[i]; i++)
			if (path_second[i] == nr)
				path = (const char*) args[1];
		if (path)
			LOG("applehost: bsd %ld \"%s\" (%lx, %lx, %lx, %lx)\n", nr, path, args[0], args[1], args[2], args[3]);
		else if (nr == SYS___sysctl && args[1] == 2 && args[0] && ((const int*) args[0])[0] == 0 && ((const int*) args[0])[1] == 3 && args[4])
			LOG("applehost: bsd 202 sysctlbyname \"%s\"\n", (const char*) args[4]); // the lookup of a name's numbers
		else if ((nr == 4 || nr == 397) && args[1] && args[2] > 0)
		{
			char text[161];
			long n = args[2] < 160 ? args[2] : 160;
			for (long i = 0; i < n; i++)
			{
				char c = ((const char*) args[1])[i];
				text[i] = c >= 32 && c < 127 ? c : '.';
			}
			text[n] = 0;
			LOG("applehost: bsd %ld write(%ld, \"%s\", %ld)\n", nr, args[0], text, args[2]);
		}
		else
			LOG("applehost: bsd %ld (%lx, %lx, %lx, %lx) from %llx\n", nr, args[0], args[1], args[2], args[3], mc->pc - 4);
			if (nr == 368 && (args[0] == 0x40 || args[0] == 0x100) && args[1])
			{
				// (a workqueue thread hands back its changes: the timers libdispatch arms go this way. A timer's
				// time, beside the clock as the emulation reads it)
				const uint64_t* list = (const uint64_t*) args[1];
				for (long i = 0; i < args[2] && i < 8; i++, list += 9)
					LOG("applehost:   returned: ident 0x%llx filter %d flags 0x%x fflags 0x%x data %lld ext %llu %llu; now %llu\n", (unsigned long long) list[0],
						(int) (int16_t) list[1], (unsigned) (uint16_t) (list[1] >> 16), (unsigned) (uint32_t) list[3], (long long) list[4],
						(unsigned long long) list[5], (unsigned long long) list[6], (unsigned long long) apple_ticks(mach_absolute_time()));
			}
			if (nr == 305) // (psynch_cvwait: the mutex's generation, the flags, then the time to wait: seconds, nanoseconds)
				LOG("applehost:   cvwait: %lx, %lx; %ld s %ld ns\n", args[4], args[5], args[6], args[7]);
	}
	{
		// A path that is no address at all (softwareupdated unlinks NULL): XNU answers EFAULT; the emulation reads it
		static const short takes_path[] = { 5, 10, 12, 15, 16, 33, 34, 56, 57, 58, 59, 132, 136, 137, 188, 190, 220, 221, 338, 340, 345, 398, 0 };
		static const short takes_path_second[] = { 463, 464, 466, 469, 470, 472, 473, 475, 476, 0 };
		bool null_path = false;
		for (int i = 0; takes_path[i]; i++)
			if (takes_path[i] == nr && (uint64_t) args[0] < 0x1000)
				null_path = true;
		for (int i = 0; takes_path_second[i]; i++)
			if (takes_path_second[i] == nr && (uint64_t) args[1] < 0x1000)
				null_path = true;
		if (null_path)
		{
			if (verbose)
				LOG("applehost[%d]: bsd %ld with no path: EFAULT\n", trace_pid, nr);
			answer(mc, -14);
			return;
		}
	}
	if (verbose && (nr == 55 || (nr == 520 && (int) args[0] <= 1) || (nr == 336 && args[0] == 7 && (int) args[1] <= 1)))
		LOG("applehost[%d]: bsd %ld (%ld, 0x%lx, 0x%lx): a reboot, or process 1 is ended, from 0x%llx\n", trace_pid, nr, args[0], args[1], args[2], mc->pc - 4);
	if (verbose && nr == 37 && ((int) args[0] <= 1 || (int) args[1] == 15) && (int) args[1] != 0)
		LOG("applehost[%d]: kill(%d, %d) from 0x%llx\n", trace_pid, (int) args[0], (int) args[1], mc->pc - 4);
	if (verbose && (nr == SYS_munmap || nr == 361) && (uint64_t) args[0] >= KERNEL_SIDE)
		LOG("applehost[%d]: bsd %ld frees 0x%lx + 0x%lx (kernel-side addresses)%s\n", trace_pid, nr, args[0], args[1], nr == 361 ? ": a thread ends" : "");
	if (watch_pattern[0])
	{
		// a diagnostic: how often the watched string is in memory, said whenever that changes (checked every few calls)
		static long calls;
		static int last = -2;
		long call = __atomic_add_fetch(&calls, 1, __ATOMIC_RELAXED);
		// was one of the places it was at cut short where it lies (the same start, then an end before its own)?
		size_t whole = strlen(watch_pattern) - (watch_pattern[strlen(watch_pattern) - 1] == '$');
		for (int i = 0; i < watch_found && i < 16; i++)
		{
			// (read where it lies: quick, so that the timing stays what it was; a probe gave an address of live memory)
			const unsigned char* now = (const unsigned char*) watch_at[i];
			if (now && watch_direct && memcmp(now, watch_pattern, whole) != 0)
			{
				LOG("applehost[%d]: watch: 0x%llx changed (call %ld, bsd %ld next; the call before: bsd %ld (%lx, %lx, %lx)): %02x %02x %02x %02x %02x %02x %02x %02x | %02x %02x %02x %02x %02x %02x %02x %02x | %02x %02x %02x %02x %02x %02x %02x %02x\n",
					trace_pid, watch_at[i], call, nr, watch_last[0], watch_last[1], watch_last[2], watch_last[3],
					now[0], now[1], now[2], now[3], now[4], now[5], now[6], now[7], now[8], now[9], now[10], now[11], now[12], now[13], now[14], now[15],
					now[16], now[17], now[18], now[19], now[20], now[21], now[22], now[23]);
				watch_at[i] = 0;
			}
		}
		watch_last[0] = nr;
		watch_last[1] = args[0];
		watch_last[2] = args[1];
		watch_last[3] = args[2];
		if (call % watch_every == 0 || (watch_closely_from && call >= watch_closely_from && call < watch_closely_from + 400))
		{
			int now = find_in_heap(watch_pattern, true);
			watch_found = now;
			if (now != last)
			{
				LOG("applehost[%d]: watch: \"%s\" is %d times in memory at call %ld (bsd %ld next)\n", trace_pid, watch_pattern, now, call, nr);
				find_in_heap(watch_pattern, false);
				last = now;
			}
		}
	}
	if (verbose && (nr == 520 || nr == 521) && args[4])
		LOG("applehost[%d]: %s: %s\n", trace_pid, nr == 521 ? "abort_with_payload" : "terminate_with_payload", (const char*) args[4]);
	if (verbose && !trace_terse && nr == 521)
	{
		// what the aborting code was holding: the memory its callee-saved registers point to (written by Linux
		// itself, which refuses an address that is not memory, where reading it here would fault)
		for (int r = 19; r <= 28; r++)
		{
			LOG("\napplehost:   x%d = 0x%llx:\n", r, mc->x[r]);
			if (mc->x[r] > 0x10000 && mc->x[r] < KERNEL_SIDE * 2)
				linux_syscall(log_fd, (long) mc->x[r], 512, 0, 0, 0, 64 /* write */);
		}
		LOG("\n");
		static char pattern[128];
		int fd = open("/private/var/db/applehost-find", O_RDONLY);
		if (fd >= 0)
		{
			ssize_t n = read(fd, pattern, sizeof(pattern) - 1);
			close(fd);
			while (n > 0 && (pattern[n - 1] == '\n' || pattern[n - 1] == 0))
				n--;
			if (n > 0)
			{
				pattern[n] = 0;
				find_in_heap(pattern, false);
			}
		}
	}
	long ret;
	if (nr == 374 || nr == 375) // kevent_qos, kevent_id: the changes asked for
		note_source_changes((const struct kevent_qos*) args[1], args[2]);
	// (kevent_qos, kevent_id: a copy of the changes is converted, where they fit, not the program's own list: a call
	// that is interrupted is made again with the same list, and a list converted twice is 42 times late)
	uint64_t timer_changes[16 * 9];
	if ((nr == 374 || nr == 375) && args[1] && args[2] > 0)
	{
		if (args[2] <= 16)
		{
			memcpy(timer_changes, (const void*) args[1], (size_t) args[2] * 72);
			args[1] = (long) timer_changes;
		}
		timers_to_nanoseconds((void*) args[1], args[2]);
	}
	if ((nr == 363 || nr == 369) && args[1] && args[2] > 0) // kevent, kevent64
	{
		const long words = nr == 363 ? 4 : 6;
		if (args[2] <= 16)
		{
			memcpy(timer_changes, (const void*) args[1], (size_t) args[2] * words * 8);
			args[1] = (long) timer_changes;
		}
		if (args[2] <= 4096)
			small_timers_to_nanoseconds((uint64_t*) args[1], args[2], words);
	}
	// (workq_kernreturn: the changes a workqueue thread hands back as it returns, WQOPS_THREAD_KEVENT_RETURN and
	// WQOPS_THREAD_WORKLOOP_RETURN: libdispatch arms its timers this way)
	if (nr == 368 && (args[0] == 0x40 || args[0] == 0x100))
		timers_to_nanoseconds((void*) args[1], args[2]);
	switch (nr)
	{
	case 197: // mmap
		if ((args[2] & 4 /* PROT_EXEC */) && !(args[3] & 0x1000 /* MAP_ANON */) && (int) args[4] >= 0 && !signature_allows_library((int) args[4]))
			ret = -1; // EPERM
		else
			ret = bsd(nr, args);
		break;
	case SYS_madvise:
		if (args[2] == 7 || args[2] == 8 || args[2] == 11)
		{
			// MADV_FREE_REUSABLE, MADV_FREE_REUSE, MADV_ZERO (Apple's malloc, of memory it has freed and takes again):
			// what comes back reads as zero, which is what malloc counts on for memory it then hands out as cleared.
			// Linux's MADV_DONTNEED does that for private anonymous memory; reuse has nothing left to do.
			uint64_t start = (args[0] + HOST_PAGE - 1) & ~(uint64_t) (HOST_PAGE - 1), end = (args[0] + args[1]) & ~(uint64_t) (HOST_PAGE - 1);
			if (args[2] == 11 && args[1]) // (XNU's MADV_ZERO: every page that the range touches)
			{
				start = args[0] & ~(uint64_t) (HOST_PAGE - 1);
				end = (args[0] + args[1] + HOST_PAGE - 1) & ~(uint64_t) (HOST_PAGE - 1);
			}
			ret = 0;
			// (no file is asked about here: two experiments' switches were, with access(), and a C++ compile, whose
			// malloc gives memory back some 350 times, listed /private/var/db 700 times for names that are not there)
			if (args[2] != 8 && end > start)
				linux_syscall((long) start, (long) (end - start), 4 /* MADV_DONTNEED */, 0, 0, 0, 233 /* madvise */);
			break;
		}
		// XNU: the pages the range touches, whatever its start (Linux wants an aligned one)
		args[1] += args[0] & (HOST_PAGE - 1);
		args[0] &= ~(HOST_PAGE - 1);
		ret = bsd(nr, args);
		break;
	case SYS_msync:
	case SYS_munmap:
	case SYS_mprotect:
		ret = (args[0] & (HOST_PAGE - 1)) || (nr == SYS_msync && !args[1]) ? -22 /* EINVAL */ : bsd(nr, args);
		if (nr == SYS_mprotect && changed_page_count && ret == 0)
			changed_pages_again((uint64_t) args[0], (uint64_t) args[1], false);
		break;
	case SYS_shared_region_check_np:
		// Where the cache is mapped: at its own address. (-1 is not an address: dyld says it is done with
		// map_with_linking_np.) NULL: the process gives the cache up, as dyld does before it starts the simulator's own.
		// It has none from then on: who looks at its memory (`sample`) must not take it for a process with the Mac's.
		if (!cache_size)
			ret = -22; // EINVAL: no cache (given up)
		else if (args[0])
		{
			if (args[0] != -1)
				*(uint64_t*) args[0] = cache_base;
			ret = 0;
		}
		else
		{
			ret = 0;
			if (mc->pc < cache_base || mc->pc >= cache_base + cache_size) // (code of the cache's own couldn't go on)
			{
				ret = linux_syscall((long) cache_base, (long) cache_size, 0, 0, 0, 0, LINUX_NR_munmap);
				cache_size = ret == 0 ? 0 : cache_size;
			}
		}
		break;
	case SYS_objc_bp_assist_cfg_np:
		ret = -78; // ENOSYS: no branch predictor to configure for objc_msgSend
		break;
	case SYS_map_with_linking_np:
		ret = -78; // ENOSYS: dyld then applies an image's fixups itself
		break;
	case SYS_bsdthread_register:
		ret = bsdthread_register(args);
		break;
	case SYS_audit_session_self:
		// A send right to the process's audit session (launchd will not start without one). A session's port is a
		// port of this process's own that stands for it here (see audit sessions below).
		audit_resolve();
		{
			int32_t session;
			memcpy(&session, audit_mine + 36, 4);
			ret = audit_port(session);
		}
		break;
	case 432: // audit_session_port(session, &port): a session's port, by its ID
	{
		uint32_t port = args[1] ? audit_port((int32_t) args[0]) : 0;
		if (port)
		{
			*(uint32_t*) args[1] = port;
			ret = 0;
		}
		else
			ret = -22; // EINVAL
		break;
	}
	case 429: // audit_session_join(port): this process moves into the session the port stands for; its ID
	{
		int32_t session = audit_session_of((uint32_t) args[0]);
		if (session == 0)
		{
			ret = -22;
			break;
		}
		audit_resolve();
		audit_enter(session);
		ret = session;
		break;
	}
	case 46: // sigaction(signal, new, old)
		// SIGSYS is how every system call of the program gets here: a handler of the program's own for it (LLVM's
		// tools set one for each signal that ends a program, so clang and swiftc do) must not replace this one, or the
		// next call ends the process ("Bad system call"). It is kept and answered back, and never runs.
		if (args[0] == 12 /* SIGSYS */)
		{
			static struct { uint64_t handler; uint32_t mask, flags; } programs_sigsys;
			const uint64_t* new = (const uint64_t*) args[1]; // (handler, trampoline, mask and flags)
			if (args[2])
				memcpy((void*) args[2], &programs_sigsys, sizeof(programs_sigsys));
			if (new)
			{
				programs_sigsys.handler = new[0];
				memcpy(&programs_sigsys.mask, &new[2], 8);
			}
			ret = 0;
			break;
		}
		if (args[1])
		{
			// ... and no handler runs with SIGSYS blocked (sudo's block every signal, sigfillset): a system call
			// made from inside one would end the process the same way.
			struct { uint64_t handler, trampoline; uint32_t mask, flags; } without;
			memcpy(&without, (const void*) args[1], sizeof(without));
			without.mask &= ~(1u << (12 - 1));
			long changed[9] = { args[0], (long) &without, args[2], args[3], args[4], args[5], args[6], args[7], args[8] };
			ret = bsd(nr, changed);
			if (changed_page_count && (args[0] == 10 /* SIGBUS */ || args[0] == 11 /* SIGSEGV */) && without.handler <= 1)
				changed_pages_watch();
			break;
		}
		ret = bsd(nr, args);
		break;
	case 59: // execve
	case 380: // __mac_execve
		ret = quarantine_refuses_program((const char*) args[0]) ? -1 /* EPERM */ : bsd(nr, args);
		break;
	case 244: // posix_spawn(&pid, path, description, arguments, environment)
		if (quarantine_refuses_program((const char*) args[1]))
		{
			ret = -1; // EPERM
			break;
		}
		// A child that is to start in another audit session (launchd, for what it starts in loginwindow's): the
		// port action that names the session's port. The child is told by a variable of its environment, which its
		// own applehost takes out again before the program sees it.
		// (while one is being started nothing is waited for: its ID is not noted yet)
		__atomic_add_fetch(&launchd_starting, 1, __ATOMIC_ACQUIRE);
		ret = audit_spawn(nr, args);
		if (ret == 0 && args[0])
			note_started(*(const int*) args[0]);
		__atomic_sub_fetch(&launchd_starting, 1, __ATOMIC_RELEASE);
		break;
	case SYS_coalition:
	{
		// launchd puts each service's processes in coalitions (resource accounting groups). There is no accounting
		// here: creating one answers a new ID, the rest succeed.
		static uint64_t next_coalition = 2;
		if (args[0] == 1 /* COALITION_OP_CREATE */ && args[1])
			*(uint64_t*) args[1] = __atomic_fetch_add(&next_coalition, 1, __ATOMIC_RELAXED);
		ret = 0;
		break;
	}
	case 97: // socket
		// A kernel event socket (PF_SYSTEM, SYSPROTO_EVENT: interfaces and addresses that come and go, read by configd,
		// which carries on without its queue and faults when there is none): one on which nothing ever arrives.
		if (args[0] == 32 && args[2] == 1)
		{
			long unix_datagram[9] = { 1, 2, 0 };
			ret = bsd(nr, unix_datagram);
			if (ret >= 0)
				event_sockets[__atomic_fetch_add(&event_socket_count, 1, __ATOMIC_RELAXED) % 8] = (int) ret;
		}
		else
			ret = bsd(nr, args);
		break;
	case 54: // ioctl
		ret = bsd(nr, args);
		if (ret < 0 && (((uint64_t) args[1] >> 8 & 0xff) == 'e' || ((uint64_t) args[1] >> 8 & 0xff) == 's'))
		{
			// its filter and the like (SIOCSKEVFILT, SIOCGKEVID...; the fsevents device's settings): taken
			bool ours = false;
			for (int i = 0; i < 8 && i < event_socket_count; i++)
				if (event_sockets[i] == (int) args[0])
					ours = true;
			if (ours)
				ret = 0;
			// FSEVENTS_CLONE ('s', 1): a descriptor of the watcher's own, written where its argument says
			// (struct fsevent_clone_args: event_list, num_events, event_queue_depth, fd)
			if (ours && ((uint64_t) args[1] >> 8 & 0xff) == 's' && (args[1] & 0xff) == 1 && args[2])
			{
				int32_t* fd_out = *(int32_t**) (args[2] + 16);
				long unix_datagram[9] = { 1, 2, 0 };
				long fd = bsd(97, unix_datagram);
				if (fd >= 0 && fd_out)
				{
					event_sockets[__atomic_fetch_add(&event_socket_count, 1, __ATOMIC_RELAXED) % 8] = (int) fd;
					*fd_out = (int32_t) fd;
				}
				else
					ret = -24; // EMFILE
			}
		}
		break;
	case 5:   // open
	case 398: // open_nocancel
	case 463: // openat
	case 464: // openat_nocancel
	{
		// /dev/fsevents (the kernel's feed of file system changes, which coreservicesd and fseventsd open and stop
		// without): a descriptor on which nothing ever arrives. No changes are reported here yet.
		const char* path = (const char*) (nr == 463 || nr == 464 ? args[1] : args[0]);
		if (path && strcmp(path, "/dev/fsevents") == 0)
		{
			long unix_datagram[9] = { 1, 2, 0 };
			ret = bsd(97, unix_datagram);
			if (ret >= 0)
				event_sockets[__atomic_fetch_add(&event_socket_count, 1, __ATOMIC_RELAXED) % 8] = (int) ret;
		}
		else if (named_descriptor(path) >= 0)
		{
			// XNU's own way: a copy of the descriptor (dupfdopen in kern_descrip.c), the file's place shared, for what
			// it was opened for and no more. Linux opens the file behind it anew, and asks for its permissions: a pipe
			// is its maker's, root's here, so bash's `<(...)` was refused to every user but root.
			const long flags = nr == 463 || nr == 464 ? args[2] : args[1];
			long asked[8] = { named_descriptor(path), 3 /* F_GETFL */ };
			const long has = bsd(92 /* fcntl */, asked);
			if (has < 0)
				ret = has;
			else if ((has & 3) != 2 /* O_RDWR */ && (has & 3) != (flags & 3))
				ret = -13; // EACCES
			else
			{
				long copy[8] = { asked[0], flags & 0x1000000 /* O_CLOEXEC */ ? 67 /* F_DUPFD_CLOEXEC */ : 0 /* F_DUPFD */, 0 };
				ret = bsd(92, copy);
			}
		}
		else
			ret = bsd(nr, args);
		break;
	}
	case 526: // fmount(type, folder, flags, data)
		// The view of a downloaded app that macOS runs at its first start: lsd mounts it (nullfs), for which a program needs
		// this entitlement. The emulation does the rest, and refuses the rest (darling-xnu's null_view.h).
		if (args[0] && strcmp((const char*) args[0], "nullfs") == 0 && !entitled("com.apple.private.nullfs_allow"))
			ret = -1; // EPERM
		else
			ret = bsd(nr, args);
		break;
	case 159: // unmount(path, flags)
	{
		// ... and to take one away too, unless it is root
		char about[2168] = ""; // (struct statfs64: the type is at +72)
		long look[9] = { args[0], (long) about };
		if (args[0] && ((call9) kernel->bsd_table[25 /* geteuid */])(0, 0, 0, 0, 0, 0, 0, 0, 0) != 0 && bsd(345 /* statfs64 */, look) == 0 && strcmp(about + 72, "nullfs") == 0
			&& !entitled("com.apple.private.nullfs_allow"))
			ret = -1; // EPERM
		else
			ret = bsd(nr, args);
		if (ret == -1)
			last_words("process %ld may not unmount %s, as on a Mac\n", linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), (const char*) args[0]);
		break;
	}
	case 347: // getfsstat64(buffer, size, flags)
	{
		// The mount table as a Mac has it: the root first, and without the host's own mounts, which the emulation
		// lists where the container sees them (below /Volumes/SystemRoot: its disks, /proc, /sys, cgroups...).
		// DiskArbitration and CarbonCore take every entry for a volume to describe.
		// (As many as there are, and some more for those that come meanwhile: the root comes after the host's own, and
		// a container that covers parts of its /proc one by one has more than a hundred before it. With the root left
		// out no path has a volume, and loginwindow stops before it logs in.)
		enum { ENTRY = 2168 };
		long count_args[9] = { 0, 0, args[2] };
		long most = bsd(nr, count_args);
		if (most < 0)
		{
			ret = most;
			break;
		}
		most += 16;
		char* all = mmap(NULL, most * ENTRY, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
		if (all == MAP_FAILED)
		{
			ret = -12;
			break;
		}
		long all_args[9] = { (long) all, most * ENTRY, args[2] };
		long count = bsd(nr, all_args);
		char* out = (char*) args[0];
		long room = out ? args[1] / ENTRY : 0, kept = 0;
		for (int pass = 0; pass < 2 && count > 0; pass++)
			for (long i = 0; i < count; i++)
			{
				char* fs = all + i * ENTRY; // struct statfs64: f_fstypename at 72, f_mntonname at 88, f_mntfromname at 1112
				bool root = strcmp(fs + 88, "/") == 0;
				// /Volumes/SystemRoot itself stays: the container's own files (a CI job's checkout, the caches) are
				// on it, and without its entry Foundation finds no volume for them and takes them for missing
				// (FileWrapper, a file reference URL: "couldn't be opened because there is no such file", which
				// stopped actool's icon export, ictool, on Visor.icon). It is marked not to be browsed. The mounts
				// below it, the host's, go.
				bool system_root = strcmp(fs + 88, "/Volumes/SystemRoot") == 0;
				if (root != (pass == 0) || (!system_root && strncmp(fs + 88, "/Volumes/SystemRoot/", 20) == 0))
					continue;
				if (system_root)
					*(uint32_t*) (fs + 64) |= 0x00100000; // MNT_DONTBROWSE
				// (Linux's /proc, which Darling mounts in the container: no volume of a Mac's. fseventsd took it for
				// one, could not make its event log there and never finished starting. Nor what a container mounts over
				// parts of it: with twelve such covers listed as volumes the login never reached the Dock.)
				if (strcmp(fs + 88, "/proc") == 0 || strncmp(fs + 88, "/proc/", 6) == 0)
					continue;
				if (strcmp(fs + 1112, "/dev/overlay") == 0 || strcmp(fs + 1112, "overlay") == 0 || strcmp(fs + 72, "overlay") == 0)
				{
					memset(fs + 1112, 0, 1024);
					strcpy(fs + 1112, "/dev/disk3s1s1");
					memset(fs + 72, 0, 16);
					strcpy(fs + 72, "apfs");
				}
				if (root)
					*(uint32_t*) (fs + 64) |= ROOT_MOUNT_FLAGS;
				if (out && kept < room)
					memcpy(out + kept * ENTRY, fs, ENTRY);
				if (!out || kept < room)
					kept++;
			}
		// ... and the container's other volumes, which iokitd publishes as disks (the Preboot volume, disk3s2, and the
		// Data volume, disk3s5): mounted where a Mac has them. With no entry for them diskarbitrationd took them for
		// disks to mount when the user logged in, could not read them (there is no device behind them) and put up
		// "The disk you attached was not readable by this computer" at every login.
		for (int extra = 0; extra < 2 && count > 0; extra++)
		{
			static const char* const where[2] = { "/System/Volumes/Preboot", "/System/Volumes/Data" };
			static const char* const from[2] = { "/dev/disk3s2", "/dev/disk3s5" };
			if (out && kept < room && kept > 0)
			{
				char* fs = out + kept * ENTRY;
				memcpy(fs, out, ENTRY); // (as the root's, the first entry: its sizes and type)
				memset(fs + 88, 0, 1024);
				strcpy(fs + 88, where[extra]);
				memset(fs + 1112, 0, 1024);
				strcpy(fs + 1112, from[extra]);
				((int32_t*) (fs + 48))[0] += 1 + extra; // f_fsid: a device of its own
				*(uint32_t*) (fs + 64) = 0x1000 | 0x800000 | 0x100000; // local, journaled, not browsed (no root, no snapshot)
			}
			if (!out || kept < room)
				kept++;
		}
		ret = count < 0 ? count : kept;
		munmap(all, most * ENTRY);
		break;
	}
	case 345: // statfs64
	case 346: // fstatfs64
	{
		// What the root is mounted from: the overlay Darling makes it of ("/dev/overlay", an "overlay" file system),
		// which no disk of IOKit's is. As on a Mac: an APFS snapshot, /dev/disk3s1s1 (iokitd publishes that disk);
		// diskarbitrationd then knows the volume, which runningboardd insists on.
		char* entries = (char*) (nr == 347 ? args[0] : args[1]);
		long room = nr == 347 ? args[1] : 2168;
		// (the Preboot volume, which CarbonCore asks about by name and takes for a volume of its own: with the
		// root's device ID it stops the program, "volume for device id already exists". A volume here too, in name.)
		// (... and the Data volume by its own name, as getfsstat lists it: the same device ID there and here)
		bool preboot = nr == 345 && args[0] && strncmp((const char*) args[0], "/System/Volumes/Preboot", 23) == 0;
		bool data = nr == 345 && args[0] && (strcmp((const char*) args[0], "/System/Volumes/Data") == 0 || strcmp((const char*) args[0], "/System/Volumes/Data/") == 0);
		ret = bsd(nr, args);
		if ((preboot || data) && ret == 0 && entries)
		{
			memset(entries + 88, 0, 1024);
			strcpy(entries + 88, preboot ? "/System/Volumes/Preboot" : "/System/Volumes/Data");
			memset(entries + 1112, 0, 1024);
			strcpy(entries + 1112, preboot ? "/dev/disk3s2" : "/dev/disk3s5");
			memset(entries + 72, 0, 16);
			strcpy(entries + 72, "apfs");
			((int32_t*) (entries + 48))[0] += preboot ? 1 : 2; // f_fsid: the device, another one
			*(uint32_t*) (entries + 64) = 0x1000 | 0x800000 | 0x100000;
			break;
		}
		long count = nr == 347 ? (ret > 0 ? ret : 0) : (ret == 0 ? 1 : 0);
		if (verbose && !trace_terse && entries && count)
			LOG("applehost:   statfs: \"%s\" on \"%s\" from \"%s\"\n", entries + 72, entries + 88, entries + 1112);
		for (long i = 0; entries && i < count && (i + 1) * 2168 <= room; i++)
		{
			char* fs = entries + i * 2168; // struct statfs64: f_fstypename at 72, f_mntonname at 88, f_mntfromname at 1112
			if (strcmp(fs + 1112, "/dev/overlay") == 0 || strcmp(fs + 1112, "overlay") == 0 || strcmp(fs + 72, "overlay") == 0)
			{
				memset(fs + 1112, 0, 1024);
				strcpy(fs + 1112, "/dev/disk3s1s1");
				memset(fs + 72, 0, 16);
				strcpy(fs + 72, "apfs");
			}
			if (strcmp(fs + 88, "/") == 0)
				*(uint32_t*) (fs + 64) |= ROOT_MOUNT_FLAGS;
		}
		// (Only what a Mac has on its system volume is said to be on it, MNT_ROOTFS. The Security framework takes a bundle
		// there, on a sealed volume, for whole without a look at its files: codesign passed every app with files changed,
		// added or gone. The other fields are the root's still.)
		if (nr != 347 && ret == 0 && entries && (*(uint32_t*) (entries + 64) & 0x4000)
			&& !(nr == 345 ? on_system_volume((const char*) args[0]) : descriptor_on_system_volume(args[0])))
			*(uint32_t*) (entries + 64) &= ~0x4000u;
		break;
	}
	case 220: // getattrlist(path, attrlist, buffer, size, options)
	case 228: // fgetattrlist(fd, attrlist, buffer, size, options)
	case 476: // getattrlistat(fd, path, attrlist, buffer, size, options)
	{
		// ATTR_VOL_MOUNTEDDEVICE: "overlay" from the emulation, as in statfs. The device the root is said to be on,
		// /dev/disk3s1s1 (Time Machine's look at a volume, which LaunchServices takes for every bundle it registers,
		// throws on a name that is no device's). The string is a reference in the buffer (offset from the reference,
		// length): the new one is put at the end and the reference pointed at it.
		const uint32_t* asked = (const uint32_t*) args[nr == 476 ? 2 : 1];
		char* buffer = (char*) args[nr == 476 ? 3 : 2];
		size_t room = (size_t) args[nr == 476 ? 4 : 3];
		bool device = asked && (asked[2] & 0x8000);
		ret = bsd(nr, args);
		if (ret == 0 && device && buffer && room >= 4)
		{
			uint32_t total = *(uint32_t*) buffer;
			static const char name[] = "/dev/disk3s1s1";
			for (uint32_t at = 4; at + 8 <= total && total <= room; at += 4)
			{
				int32_t offset = *(int32_t*) (buffer + at);
				uint32_t length = *(uint32_t*) (buffer + at + 4);
				if (length != 8 || offset <= 0 || at + (uint32_t) offset + 8 > total || memcmp(buffer + at + offset, "overlay", 8) != 0)
					continue;
				uint32_t end = (total + 7) & ~7u;
				if (end + sizeof(name) + 1 > room)
					break;
				memset(buffer + total, 0, end - total);
				memcpy(buffer + end, name, sizeof(name));
				*(int32_t*) (buffer + at) = (int32_t) (end - at);
				*(uint32_t*) (buffer + at + 4) = sizeof(name);
				*(uint32_t*) buffer = (end + sizeof(name) + 3) & ~3u;
				break;
			}
		}
		break;
	}
	case 427: // fsgetpath(buffer, size, fsid, object)
		// The file of the dyld cache, which dyld and the log tools find by the file system and object ID that the
		// cache's dynamic data holds (the emulation cannot go from an ID to a path): the cache as Apple ships it,
		// where a Mac has it, if the root has kept it (the log's format strings are read from it), or the baked one.
		ret = bsd(nr, args);
		if (ret < 0 && cache_inode && (uint64_t) args[3] == cache_inode && args[0])
		{
			const char* original = "/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e";
			const char* path = access(original, R_OK) == 0 ? original : BAKED "/dyld_shared_cache_arm64e";
			size_t need = strlen(path) + 1;
			if ((size_t) args[1] >= need)
			{
				memcpy((void*) args[0], path, need);
				ret = (long) need;
			}
		}
		break;
	case 92: // fcntl(fd, command, argument)
	case 406: // fcntl_nocancel
		// A file's data protection class, as on a volume that has none to offer: every file is of class D (kept
		// available), and setting a class does nothing. (The emulation refuses both; containermanagerd then
		// answers every program that asks for a container with an error and stops.)
		if (args[1] == 63 /* F_GETPROTECTIONCLASS */)
			ret = 4;
		else if (args[1] == 64 /* F_SETPROTECTIONCLASS */)
			ret = 0;
		else
		{
			if (args[1] == 61 || args[1] == 83 || args[1] == 97 || args[1] == 103) // F_ADDFILESIGS, ..._FOR_DYLD_SIM, ..._RETURN, ..._INFO
				quarantine_hold_library((int) args[0]);
			ret = bsd(nr, args);
		}
		break;
	case 169: // csops(pid, operation, buffer, size)
	case 170: // csops_audittoken(pid, operation, buffer, size, token)
		// A program's entitlements (operation 7, the property list; 16, its DER form): what its code signature
		// grants it, which the kernel keeps from when it loaded the program. The emulation has none, and servers that
		// ask about their callers turn them away (WindowServer, loginwindow's session: SecTaskCopyValueForEntitlement).
		// Read here from the signature in the program's file.
		// (Operation 10 is the whole signature: Security checks a caller against a requirement with it, and with the
		// code directory's hash below. The emulation gave the signature of another part of the file than the one the
		// hash here is of (arm64 and arm64e, in Xcode's DTServiceHub), "cdhash mismatch", and an XPC service with
		// _AllowedClients turned its own client away. One too large for the buffer is left to the emulation.)
		if (args[1] == 7 || args[1] == 16 || args[1] == 10)
		{
			const long room = 0x400000;
			uint8_t* blob = scratch(room);
			char path[1024] = "";
			const uint32_t* token = nr == 170 ? (const uint32_t*) args[4] : NULL;
			int pid = args[0] ? (int) args[0] : token && token[5] ? (int) token[5] : (int) getpid();
			struct program_said said = { 0 };
			int fd = blob ? program_open(pid, &said) : -1;
			long length = program_blob(fd, &said, args[1] == 7 ? 0xfade7171u : args[1] == 16 ? 0xfade7172u : 0xfade0cc0u, blob, room);
			if (fd >= 0)
				close(fd);
			if (verbose)
				program_of(pid, path, sizeof(path));
			if (length > room)
				length = 0;
			// (the emulation's answer below is a simulator's program's: what it is entitled to stands in a section of its own, which
			// the simulator's programs go by, and macOS' don't)
			if (fd >= 0 && length == 0 && args[1] != 10 && !(program_platform(0) == 7 && program_platform(pid) == 7))
				length = -1;
			if (verbose)
				LOG("applehost[%d]: csops %ld of process %ld (%s): %ld bytes of entitlements\n", trace_pid, args[1], args[0], path, length);
			if (length > 0 && args[2])
			{
				if ((uint64_t) args[3] < 8)
					ret = -34; // ERANGE
				else if ((uint64_t) length > (uint64_t) args[3])
				{
					// (too small: a header that says how long, as XNU answers)
					uint8_t header[8] = { 0, 0, 0, 0, (uint8_t) (length >> 24), (uint8_t) (length >> 16), (uint8_t) (length >> 8), (uint8_t) length };
					memcpy((void*) args[2], header, 8);
					ret = -34;
				}
				else
				{
					memcpy((void*) args[2], blob, length);
					ret = 0;
				}
				scratch_done(blob, room);
				break;
			}
			scratch_done(blob, room);
			if (length < 0 && args[2] && args[1] == 16 && said.written)
			{
				ret = -85; // EBADEXEC
				break;
			}
			if (length < 0 && args[2])
			{
				// (none, or its file was written to since it started: an empty one, as XNU answers)
				ret = (uint64_t) args[3] < 8 ? -34 : 0;
				if (ret == 0)
					memset((void*) args[2], 0, 8);
				break;
			}
		}
		if (args[1] == 6 && args[2] && (uint64_t) args[3] >= 8)
		{
			// (operation 6, where in its file the running program starts: the arm64e slice of a file of several.
			// Security makes the caller's code object from it: authd, for everyone who connects.)
			const uint32_t* token = nr == 170 ? (const uint32_t*) args[4] : NULL;
			uint64_t offset = program_offset(args[0] ? (int) args[0] : token && token[5] ? (int) token[5] : (int) getpid());
			memcpy((void*) args[2], &offset, 8);
			ret = 0;
			break;
		}
		if (args[1] == 0 && args[2] && (uint64_t) args[3] >= 4)
		{
			// (operation 0, the program's status)
			ret = bsd(nr, args);
			if (ret == 0)
			{
				const uint32_t* token = nr == 170 ? (const uint32_t*) args[4] : NULL;
				uint32_t* status = (uint32_t*) args[2];
				*status = code_status(args[0] ? (int) args[0] : token && token[5] ? (int) token[5] : (int) getpid(), *status);
			}
			break;
		}
		if (args[1] == 5 && args[2] && (uint64_t) args[3] >= 20)
		{
			// (operation 5, the code directory's hash: 20 bytes of its SHA-256, or its SHA-1 for an old one. As it was when the
			// program started, whatever its file holds now)
			const uint32_t* token = nr == 170 ? (const uint32_t*) args[4] : NULL;
			struct program_said said;
			int fd = program_open(args[0] ? (int) args[0] : token && token[5] ? (int) token[5] : (int) getpid(), &said);
			uint8_t hash[32];
			memcpy(hash, said.hash, sizeof(hash));
			bool hashed = said.said ? said.words[0] || said.words[1] || said.words[2] || said.words[3] : code_directory_hash(fd, hash);
			if (hashed)
			{
				memcpy((void*) args[2], hash, 20);
				ret = 0;
			}
			else
				ret = said.unknown ? -3 /* ESRCH */ : fd >= 0 ? -2 : bsd(nr, args);
			if (fd >= 0)
				close(fd);
			break;
		}
		if (args[1] == 11 || args[1] == 14)
		{
			// (operation 11, the signing identifier, and 14, the team's: strings of the signature's code directory,
			// answered after an 8-byte header that holds the whole length; containermanagerd knows its callers by
			// the first)
			const long room = 0x40000;
			uint8_t* directory = scratch(room);
			char path[1024] = "";
			const uint32_t* token = nr == 170 ? (const uint32_t*) args[4] : NULL;
			int pid = args[0] ? (int) args[0] : token && token[5] ? (int) token[5] : (int) getpid();
			long length = 0;
			const char* string = NULL;
			struct program_said said = { 0 };
			int fd = directory ? program_open(pid, &said) : -1;
			bool there = fd >= 0;
			length = program_blob(fd, &said, 0xfade0c02u, directory, room);
			if (fd >= 0)
				close(fd);
			if (verbose)
				program_of(pid, path, sizeof(path));
			// (its strings are at its start, before the hashes of the program's pages: a large program's directory,
			// Nimbus' 440 KB, is longer than this. Taken for "no such string" before, and secinitd then stopped the
			// app in libsecinit, before its main.)
			if (length > room)
				length = room;
			if (length >= 52)
			{
				uint32_t version = big32(directory + 8);
				uint32_t at = args[1] == 11 ? big32(directory + 20) : version >= 0x20200 ? big32(directory + 48) : 0;
				if (at && at < (uint32_t) length && memchr(directory + at, 0, length - at))
					string = (const char*) directory + at;
			}
			if (verbose)
				LOG("applehost[%d]: csops %ld of process %ld (token's %u; %s): %s\n", trace_pid, args[1], args[0], token ? token[5] : 0, path,
					string ? string : "none");
			if (string && args[2])
			{
				uint32_t whole = (uint32_t) strlen(string) + 1 + 8;
				uint8_t header[8] = { 0, 0, 0, 0, (uint8_t) (whole >> 24), (uint8_t) (whole >> 16), (uint8_t) (whole >> 8), (uint8_t) whole };
				if ((uint64_t) args[3] < 8)
					ret = -34; // ERANGE
				else
				{
					memcpy((void*) args[2], header, 8);
					if ((uint64_t) args[3] < whole)
						ret = -34;
					else
					{
						memcpy((char*) args[2] + 8, string, whole - 8);
						ret = 0;
					}
				}
				scratch_done(directory, room);
				break;
			}
			scratch_done(directory, room);
			if (there && !string)
			{
				ret = -2; // ENOENT: no such string in its signature (or no signature)
				break;
			}
		}
		if (args[1] == 17 && args[2] && (uint64_t) args[3] >= 4)
		{
			// (operation 17, the validation category: who vouched for the signature. 1 is the platform's own, which
			// is all that runs here. secinitd asks it of a sandboxed program that registers with it, and answered
			// "CodeSignatureError" when the call was unknown: WallpaperAgent and every other App Sandbox program
			// then stopped in libsecinit before its main.)
			*(uint32_t*) args[2] = 1;
			ret = 0;
			break;
		}
		ret = bsd(nr, args);
		break;
	case 357: // getaudit_addr(info, length)
		// The audit session of the process (the emulation has none; see audit sessions below)
		if (args[0] && (uint64_t) args[1] >= sizeof(audit_mine))
		{
			audit_resolve();
			memcpy((void*) args[0], audit_mine, sizeof(audit_mine));
			ret = 0;
		}
		else
			ret = -22; // EINVAL
		break;
	case 358: // setaudit_addr(info, length)
		if (args[0] && (uint64_t) args[1] >= sizeof(audit_mine))
		{
			audit_resolve();
			memcpy(audit_mine, (const void*) args[0], sizeof(audit_mine));
			int32_t session;
			memcpy(&session, audit_mine + 36, 4);
			if (session == -1) // AU_ASSIGN_ASID: a new session, this process its first
			{
				session = 100000 + (int32_t) getpid();
				memcpy(audit_mine + 36, &session, 4);
			}
			audit_store();
			audit_tell();
			ret = 0;
		}
		else
			ret = -22;
		break;
	case 351: // auditon(command, data, length)
		if (args[0] == 32 /* A_GETSINFO_ADDR: a session's information, by its ID */ && args[1] && (uint64_t) args[2] >= sizeof(audit_mine))
		{
			int32_t session;
			memcpy(&session, (const char*) args[1] + 36, 4);
			char name[32];
			snprintf(name, sizeof(name), "s%d", session);
			uint8_t info[48];
			audit_resolve();
			if (audit_read(name, info))
				memcpy((void*) args[1], info, sizeof(info));
			else if (session == 100000)
			{
				uint8_t first[48] = { 0xff, 0xff, 0xff, 0xff };
				memcpy(first + 36, &session, 4);
				memcpy((void*) args[1], first, sizeof(first));
			}
			else
			{
				ret = -3; // ESRCH: no such session
				break;
			}
			ret = 0;
			break;
		}
		ret = bsd(nr, args);
		break;
	case 454: // system_override
		ret = 0; // launchd, as shutdown begins: system-wide I/O throttling and the like set aside; there is none
		break;
	case 293: // identitysvc
		// opendirectoryd registers as the kernel's resolver of identities (users and groups to UUIDs and SIDs, for
		// file permissions) and its worker waits for a question. No file system here asks one: registering and
		// the cache calls succeed, a worker (opcode bit 1) waits until a signal.
		if (args[0] & 2)
		{
			linux_syscall(0, 0, 0, 0, 0, 0, 73 /* ppoll: nothing to wait for, no timeout */);
			ret = -4; // EINTR
		}
		else
			ret = 0;
		break;
	case SYS_coalition_ledger:
		ret = 0; // limits on a coalition's ledger: none kept
		break;
	case SYS_coalition_info:
		// (flavor, &cid, buffer, &size). Resource usage (1): nothing measured, all zero. The others set something
		// (2 names the coalition, from the buffer: it is the caller's string, not to be written) or ask what is not kept.
		if (args[0] == 1 && args[2] && args[3])
			memset((void*) args[2], 0, *(size_t*) args[3]);
		ret = 0;
		break;
	case SYS_setsid:
		// process 1 is made a session leader before it is started; launchd makes itself one and takes "you are one"
		// for a fatal error
		ret = bsd(nr, args);
		if (ret == -1 /* EPERM */)
		{
			long none[9] = { 0 };
			long pid = bsd(SYS_getpid, none);
			if (pid == 1)
				ret = pid;
		}
		break;
	case SYS___sysctl:
		if (args[0] && args[1] >= 1 && ((const int*) args[0])[0] == SYSCTL_OWN)
		{
			ret = own_sysctl(((const int*) args[0])[1], (void*) args[2], (size_t*) args[3], (const void*) args[4], (size_t) args[5]);
			break;
		}
		if (args[1] == 4 && args[0] && ((const int*) args[0])[0] == 0 && ((const int*) args[0])[1] == 4
			&& ((const int*) args[0])[2] == SYSCTL_OWN)
		{
			// one of ours' kind and format, which the sysctl tool asks for before it prints a value: an int, a
			// 64-bit one or a string, by the value's size
			unsigned index = (unsigned) ((const int*) args[0])[3];
			ret = -2; // ENOENT
			if (index < sizeof(own_sysctls) / sizeof(own_sysctls[0]) && args[2] && args[3] && *(size_t*) args[3] >= 6)
			{
				size_t length = own_sysctls[index].length;
				uint32_t kind = 0x80000000 /* CTLFLAG_RD */ | (length == 4 ? 2 : length == 8 ? 4 : 3);
				memcpy((void*) args[2], &kind, 4);
				((char*) args[2])[4] = length == 4 ? 'I' : length == 8 ? 'Q' : 'A';
				((char*) args[2])[5] = 0;
				*(size_t*) args[3] = 6;
				ret = 0;
			}
			break;
		}
		if (args[1] == 2 && args[0] && ((const int*) args[0])[0] == 0 && ((const int*) args[0])[1] == 3 && args[4])
		{
			// a name's numbers: the emulation's, or (a name it does not have) one of ours
			// (ours first: kern.hv_vmm_present is one the emulation has too, as 0)
			int index = own_sysctl_index((const char*) args[4], (size_t) args[5]);
			if (index < 0)
				ret = bsd(nr, args);
			if (index >= 0 && args[2] && args[3] && *(size_t*) args[3] >= 2 * sizeof(int))
			{
				((int*) args[2])[0] = SYSCTL_OWN;
				((int*) args[2])[1] = index;
				*(size_t*) args[3] = 2 * sizeof(int);
				ret = 0;
			}
			break;
		}
		// hw.machine and hw.model by their numbers ({ CTL_HW, HW_MACHINE } and { CTL_HW, HW_MODEL }): ours, as by name.
		// avconferenced's hardware settings ask for the model so, and compared the NULL the emulation's ENOENT left:
		// a crash at every start.
		if (args[1] == 2 && args[0] && ((const int*) args[0])[0] == 6 /* CTL_HW */
			&& (((const int*) args[0])[1] == 1 || ((const int*) args[0])[1] == 2))
		{
			const char* name = ((const int*) args[0])[1] == 1 ? "hw.machine" : "hw.model";
			ret = own_sysctl(own_sysctl_index(name, strlen(name) + 1), (void*) args[2], (size_t*) args[3], NULL, 0);
			break;
		}
		// kern.hostid, which the emulation does not have: 0, as a Mac's is. libbsm reads it for the host of an
		// audit session's terminal, and loginwindow gives a login up when that fails ("Error calling set terminal").
		if (args[1] == 2 && args[0] && ((const int*) args[0])[0] == 1 && ((const int*) args[0])[1] == 11)
		{
			size_t* length = (size_t*) args[3];
			if (args[2] && length && *length >= 4)
				memset((void*) args[2], 0, 4);
			if (length)
				*length = 4;
			ret = 0;
			break;
		}
		// kern.osversion: the build of the root's own system (the emulation names the one Darling was made for)
		if (os_build[0] && args[1] == 2 && args[0] && ((const int*) args[0])[0] == 1 && ((const int*) args[0])[1] == 65)
		{
			size_t need = strlen(os_build) + 1;
			size_t* length = (size_t*) args[3];
			if (args[2] && length && *length >= need)
				memcpy((void*) args[2], os_build, need);
			if (length)
				*length = need;
			ret = 0;
		}
		else
		{
			ret = bsd(nr, args);
			if (ret < 0 && verbose && args[0] && args[1] >= 2 && ((const int*) args[0])[0] != 0)
				LOG("applehost[%d]: sysctl { %d, %d, %d } (%ld numbers) = %ld\n", trace_pid, ((const int*) args[0])[0],
					((const int*) args[0])[1], args[1] >= 3 ? ((const int*) args[0])[2] : 0, args[1], ret);
		}
		break;
	case SYS_fsctl:
	case SYS_ffsctl:
		// FSIOC_GET_GRAFT_INFO: how many cryptexes are grafted on a volume (and whether a file is in one). None here:
		// the OS cryptex's files are part of the root. cryptexd asks it of /System/Volumes/Preboot as it starts, and
		// with the emulation's ENOTTY aborted ("Failed to copy grafted system cryptexes").
		if ((unsigned long) args[1] == FSIOC_GET_GRAFT_INFO && args[2])
		{
			memset((void*) args[2], 0, 8); // count, index, in a graft, padding; the buffer pointer stays
			ret = 0;
			break;
		}
		ret = bsd(nr, args);
		break;
	case SYS_dup2:
		// onto itself: the descriptor, if it is one (Linux has only dup3, which refuses that)
		if (args[0] == args[1])
			ret = linux_syscall(args[0], 1 /* F_GETFD */, 0, 0, 0, 0, LINUX_NR_fcntl) >= 0 ? args[0] : -9 /* EBADF */;
		else
			ret = bsd(nr, args);
		break;
	case SYS_crossarch_trap:
		ret = -78; // ENOSYS: not a translated process
		break;
	case 236: // setxattr
	case 237: // fsetxattr
		// A code signature kept in extended attributes (com.apple.cs.CodeDirectory and the like, on a signed file
		// that is no Mach-O: some kilobytes) is more than ext4 keeps for one file (a block, 4 KB, for all of a
		// file's attributes: ENOSPC). APFS has no such limit, and cpio, unpacking Swift's toolchain package for
		// Bazel, takes the refusal for "Failed to restore metadata" and fails the whole archive. Nothing here
		// checks such a signature: said to be kept, and not kept.
		ret = bsd(nr, args);
		if (ret == -28 /* ENOSPC */ && args[1] && strncmp((const char*) args[1], "com.apple.cs.", 13) == 0)
			ret = 0;
		break;
	case 501: // necp_open
		ret = necp_open_here();
		break;
	case 502: // necp_client_action
		ret = necp_client_action_here((int) args[0], (uint32_t) args[1], (uint8_t*) args[2], (size_t) args[3], (uint8_t*) args[4], (size_t) args[5]);
		break;
	case SYS_proc_info:
		if (args[0] == PROC_INFO_CALL_SET_DYLD_IMAGES)
		{
			// dyld tells the kernel where its image list is, for whoever asks the task for it: task_info(TASK_DYLD_INFO),
			// which the server answers, and waits to answer until it has been told. Darling's dyld told it of its own list,
			// of applehost and Darling's libraries; this is the list of the program's, and with applehost as one image the
			// only telling there is (without it Xcode's ibtoold, which asks about itself, waited for ever, and actool for
			// ibtoold). Apple's dyld gives the list itself (its dyld_all_image_infos, 368 bytes: version 17, then the
			// image count, the array, the notifier...), whose place is the answer; it was read as a task_dyld_info (the
			// address, the size), and the server answered with the list's first words: 0x100000011 for the address, and
			// a debugger that attached found no images (lldb: "No executable module"). A buffer of a task_dyld_info's
			// size is still read as one.
			if (args[4] && (uint64_t) args[5] > 24)
				kernel->set_dyld_info((uint64_t) args[4], (uint64_t) args[5]);
			else if (args[4] && (uint64_t) args[5] >= 16)
			{
				uint64_t list[2];
				memcpy(list, (const void*) args[4], sizeof(list));
				kernel->set_dyld_info(list[0], list[1]);
			}
			ret = 0;
		}
		else if (args[0] == 2 && args[2] == 30 && args[4] && args[5] >= 4)
		{
			// PROC_PIDPLATFORMINFO: the platform a process was built for, from its program. (It said macOS for every
			// process: the simulator's container manager, which asks it of whoever calls, then kept the simulator's
			// containers the way a Mac's are kept, by bundle identifier instead of by UUID, and its installer could
			// install no app: "container_regenerate_uuid: INVALID_CONTAINER_OBJECT".)
			*(uint32_t*) args[4] = program_platform((int) args[1]);
			ret = 4;
		}
		else if (args[0] == 2 && args[2] == 19 && args[4] && args[5] >= 8)
		{
			// PROC_PIDARCHINFO: a process's CPU type and subtype. arm64 (the type's 64-bit flag with 12), subtype
			// arm64e (2), as everything of Apple's here. (`simctl spawn` asks it of the simulator's launchd before
			// it starts a program there: unanswered, nothing could be spawned into a device, its `log` among them.)
			((uint32_t*) args[4])[0] = 0x0100000c;
			((uint32_t*) args[4])[1] = 2;
			ret = 8;
		}
		else if (args[0] == 2 && args[2] == 18 && args[4] && args[5] >= 192)
		{
			// PROC_PIDT_BSDINFOWITHUNIQID: proc_bsdinfo (136 bytes) and proc_uniqidentifierinfo (56), from the two
			// flavors the emulation has
			memset((void*) args[4], 0, 192);
			long info[9] = { 2, args[1], 3, 0, args[4], 136 };
			ret = bsd(nr, info);
			if (ret >= 0)
			{
				long unique[9] = { 2, args[1], 17, 0, args[4] + 136, 56 };
				if (bsd(nr, unique) < 0)
				{
					// uuid (16 bytes), then the process's and its parent's unique IDs: their pids here
					const uint32_t* b = (const uint32_t*) args[4];
					uint64_t* u = (uint64_t*) (args[4] + 136 + 16);
					u[0] = b[3]; // pbi_pid
					u[1] = b[4]; // pbi_ppid
				}
				program_uuid((int) args[1], (uint8_t*) (args[4] + 136));
				*(uint32_t*) args[4] |= 0x10; // PROC_FLAG_LP64: every program here is 64-bit (`log` reads %ld values by it)
				ret = 192;
			}
		}
		else
		{
			ret = bsd(nr, args);
			// PROC_PIDUNIQIDENTIFIERINFO: the UUID is that of the program's arm64e part, the one that runs
			if (args[0] == 2 && args[2] == 17 && ret >= 16 && args[4])
				program_uuid((int) args[1], (uint8_t*) args[4]);
			if (args[0] == 2 && args[2] == 3 && ret >= 4 && args[4])
				*(uint32_t*) args[4] |= 0x10; // PROC_PIDTBSDINFO: its flags, likewise
			if (args[0] == 2 && args[2] == 13 && ret >= 36 && args[4])
				*(uint32_t*) (args[4] + 32) |= 0x10; // PROC_PIDT_SHORTBSDINFO: its flags are after the name
		}
		break;
	case SYS___mac_syscall:
		// AMFI's answer to dyld: what this process may do with DYLD_ variables and the like. Everything: there is
		// no code signing policy here.
		if (args[0] && strcmp((const char*) args[0], "AMFI") == 0 && args[1] == AMFI_CHECK_DYLD_POLICY_SELF && args[2])
		{
			uint64_t* out = ((uint64_t**) args[2])[1];
			if (out)
				*out = 0x3ff;
			ret = 0;
		}
		else if (args[0] && strcmp((const char*) args[0], "AMFI") == 0 && args[1] == 0x66 && args[2])
		{
			// amfi_launch_constraint_matches_process: does a process (its audit token) meet a launch constraint?
			// It does: no signing policy here. (What is asked holds, at +0x30, where the reason for a "no" goes:
			// zero. containermanagerd asks before it lets a program have a group's container; airportd would not
			// start without the one for its logs.)
			uint32_t* reason = *(uint32_t**) ((char*) args[2] + 0x30);
			if (reason)
				*reason = 0;
			ret = 0;
		}
		else if (args[0] && strcmp((const char*) args[0], "Quarantine") == 0 && args[1] == 0xb4 && args[2])
		{
			// responsibility_get_pid_responsible_for_pid: which process answers for a process: what it may do is asked
			// about that one (TCC). A program answers for those it starts, launchd for none, and nobody for launchd; the
			// server has it. What is asked: the process, where the answer goes, where its unique ID goes.
			uint64_t** asked = (uint64_t**) args[2];
			int answers = 0, file = -1;
			unsigned version;
			bool ended;
			struct program_said said;
			if (kernel->responsible_process((int) (uint64_t) asked[0], 0, false, &answers, &version, &ended, &file,
				&said.words[0], &said.words[1], &said.words[2], &said.words[3], &said.status) != 0)
			{
				ret = -3; // ESRCH
				break;
			}
			uint64_t pid = answers ? (uint64_t) answers : (uint64_t) -1;
			if (asked[1])
				*asked[1] = pid;
			if (asked[2])
				*asked[2] = pid;
			if (asked[3] && asked[4])
			{
				// (... and its program's path: the room's address, then the buffer's)
				char path[1024];
				uint64_t need = answers && program_of(answers, path, sizeof(path)) ? strlen(path) + 1 : 0;
				if (need && *asked[3] >= need)
					memcpy(asked[4], path, need);
				*asked[3] = need;
			}
			ret = 0;
		}
		else if (args[0] && strcmp((const char*) args[0], "Quarantine") == 0 && args[1] == 0xb6 && args[2])
		{
			// ... and who that is (responsibility_get_attribution_for_audittoken): twenty-five words, the process asked
			// about and its version, then where each thing goes, what has no fixed size as its length's address (the room
			// there, then what was written) and the buffer's: the audit token (+0x10), the program's path (+0x18, +0x20),
			// its team (+0x30, +0x38), its signing identifier (+0x40, +0x48), its entitlements, as the kernel packs a
			// property list (+0x60, +0x68), the platform and the SDK it was built for (+0x88, +0x90), its signature's flags
			// (+0x98), its file's device and number (+0xa0, +0xa8) and whether it is signed (+0xc0). The others aren't known
			// here: nothing is written there but lengths of 0.
			// All of it is what the program was as it started, and stays so when its file is opened for writing later,
			// or has other contents since, whether it still runs or has ended: a Mac takes nothing away here, unlike in csops'
			// answers (tools/calls/program-answered.mac.txt). (Only the platform and the SDK aren't known any more when the
			// file has other contents.)
			uint64_t* asked = (uint64_t*) args[2];
			int pid = 0, fd = -1;
			unsigned version = 0;
			bool ended = false;
			struct program_said said = { 0 };
			if (kernel->responsible_process((int) asked[0], (unsigned) asked[1], true, &pid, &version, &ended, &fd,
				&said.words[0], &said.words[1], &said.words[2], &said.words[3], &said.status) != 0 || pid == 0 || (ended && fd < 0))
			{
				ret = -3; // ESRCH
				break;
			}
			// (one that has ended is still who it was: its program is asked about, by its file)
			said.said = fd >= 0;
			if (fd < 0 && !ended)
				fd = program_open(pid, &said);
			said.written = false;
			uint32_t status = 0, built_for[2] = { 0 }; // (no file to ask: nothing is said for it)
			char path[1024];
			const long room = 0x40000;
			uint8_t* directory = scratch(room);
			uint8_t* packed = scratch(ENTITLEMENTS_ROOM);
			long packed_length = 0;
			const char* identifier = "";
			struct stat file = { 0 };
			path[0] = 0;
			if (fd >= 0)
			{
				if (!file_path(fd, path) || strstr(path, " (deleted)"))
					path[0] = 0;
				long length = directory && packed ? program_blob(fd, &said, 0xfade7172u, directory, room) : 0;
				if (length > 8 && length <= room)
					packed_length = packed_list(directory + 8, length - 8, packed, ENTITLEMENTS_ROOM);
				length = directory ? program_blob(fd, &said, 0xfade0c02u, directory, room) : 0;
				uint8_t now[32] = { 0 };
				if (!code_directory_hash(fd, now) || memcmp(now, said.hash, sizeof(now)) == 0)
					program_built_for(fd, built_for);
				fstat(fd, &file);
				close(fd);
				if (length > room)
					length = room; // (its strings are at its start)
				if (length >= 52)
				{
					// (valid and signed, and of its own flags those that a program's signature may have)
					status = 0x20000001 | (big32(directory + 12) & 0x33f02) | (said.status ? 0 : 0x4000000);
					uint32_t at = big32(directory + 20);
					if (at && at < (uint32_t) length && memchr(directory + at, 0, length - at))
						identifier = (const char*) directory + at;
				}
			}
			struct { int length_at, buffer_at; const void* what; uint64_t length; } things[] = {
				{ 0x18, 0x20, path, path[0] ? strlen(path) + 1 : 0 }, { 0x30, 0x38, "", 0 },
				{ 0x40, 0x48, identifier, identifier[0] ? strlen(identifier) + 1 : 0 }, { 0x60, 0x68, packed, (uint64_t) packed_length } };
			for (unsigned i = 0; i < sizeof(things) / sizeof(things[0]); i++)
			{
				uint64_t* length = (uint64_t*) asked[things[i].length_at / 8];
				char* buffer = (char*) asked[things[i].buffer_at / 8];
				if (length && buffer && things[i].length && *length >= things[i].length)
					memcpy(buffer, things[i].what, things[i].length);
				if (length)
					*length = things[i].length;
			}
			if (asked[0x10 / 8])
			{
				uint32_t token[8] = { 0xffffffffu, 0, 0, 0, 0, (uint32_t) pid, 0, version }, about[34] = { 0 };
				long a[9] = { 2 /* PROC_INFO_CALL_PIDINFO */, pid, 3 /* PROC_PIDTBSDINFO */, 0, (long) about, sizeof(about) };
				if (bsd(336 /* proc_info */, a) == sizeof(about))
					memcpy(token + 1, about + 5, 4 * 4); // (its user and group, and the real ones)
				memcpy((void*) asked[0x10 / 8], token, sizeof(token));
			}
			if (asked[0x88 / 8])
				*(uint32_t*) asked[0x88 / 8] = built_for[0];
			if (asked[0x90 / 8])
				*(uint32_t*) asked[0x90 / 8] = built_for[1];
			if (asked[0x98 / 8])
				*(uint64_t*) asked[0x98 / 8] = status;
			if (asked[0xa0 / 8])
				*(uint32_t*) asked[0xa0 / 8] = (uint32_t) file.st_dev;
			if (asked[0xa8 / 8])
				*(uint64_t*) asked[0xa8 / 8] = file.st_ino;
			if (asked[0xc0 / 8])
				*(uint8_t*) asked[0xc0 / 8] = status != 0;
			scratch_done(packed, ENTITLEMENTS_ROOM);
			if (verbose)
				LOG("applehost[%d]: who answers for process %d: %d%s, %s (%s)\n", trace_pid, (int) asked[0], pid, ended ? " (what has ended)" : "", path, identifier);
			scratch_done(directory, room);
			ret = 0;
		}
		else if (args[0] && strcmp((const char*) args[0], "Quarantine") == 0 && (args[1] == 0x50 || args[1] == 0x52) && args[2])
		{
			// The flag of a file by its path (0x50) or descriptor (0x52), as libquarantine reads it: the file, where the
			// room's length is (the text's goes there), the room. The text is the extended attribute's after "q/".
			// ENOATTR says "not quarantined". (Success with nothing written was a broken flag to libquarantine, EINVAL:
			// Gatekeeper's service ended every assessment with it, before it had looked at the app.)
			static const char name[] = "com.apple.quarantine";
			uint64_t* asked = (uint64_t*) args[2];
			uint64_t* length = (uint64_t*) asked[1];
			char* text = (char*) asked[2];
			char flag[4096];
			long given[8] = { (long) asked[0], (long) name, (long) flag, sizeof(flag), 0, 0 };
			ret = bsd(args[1] == 0x50 ? 234 /* getxattr */ : 235 /* fgetxattr */, given);
			if (ret == -93 /* ENOATTR */) // (the attribute isn't there on a flagged image's volume either; this call tells it)
				ret = volume_flag(args[1] == 0x50 ? (const char*) asked[0] : NULL, (int) asked[0], flag, sizeof(flag));
			if (ret >= 0 && (!length || !text || *length < (uint64_t) ret + 2))
				ret = -34 /* ERANGE */;
			if (ret >= 0)
			{
				memcpy(text, "q/", 2);
				memcpy(text + 2, flag, ret);
				*length = ret + 2;
				ret = 0;
			}
		}
		else if (args[0] && strcmp((const char*) args[0], "Quarantine") == 0 && (args[1] == 0x51 || args[1] == 0x53) && args[2])
		{
			// ... and set, by path (0x51) or descriptor (0x53): the file, the text's length, the text ("q/" first, and a
			// zero last). An owner may do this with a file that is only to read, as the kernel is who writes it.
			static const char name[] = "com.apple.quarantine";
			const uint64_t* asked = (const uint64_t*) args[2];
			const char* text = (const char*) asked[2];
			long length = text && asked[1] <= 4096 ? (long) strnlen(text, asked[1]) - 2 : 0;
			char changed[1200];
			if (length <= 0 || memcmp(text, "q/", 2) != 0)
				ret = -22 /* EINVAL */;
			else
			{
				char had[1200];
				long look[9] = { (long) asked[0], (long) name, (long) had, sizeof(had) - 1, 0, 0 };
				long was = as_the_kernel(args[1] == 0x51 ? 234 /* getxattr */ : 235 /* fgetxattr */, look);
				had[was > 0 ? was : 0] = 0;
				if (was == -34 /* ERANGE: longer than any of ours, and so not known */)
					strcpy(had, "6");
				length = quarantine_set(text + 2, had, changed, sizeof(changed));
				long given[9] = { (long) asked[0], (long) name, (long) changed, length, 0, 0 };
				ret = as_the_kernel(args[1] == 0x51 ? 236 /* setxattr */ : 237 /* fsetxattr */, given);
			}
		}
		else if (args[0] && strcmp((const char*) args[0], "Quarantine") == 0 && args[1] == 0x58 && args[2])
		{
			// The flag of a mounted image (qtn_file_init_with_mount_point): the length and its room, the folder, the text
			uint64_t* asked = (uint64_t*) args[2];
			uint64_t* length = (uint64_t*) asked[1];
			char flag[1200];
			ret = asked[0] && length && asked[2] ? volume_flag((const char*) asked[0], -1, flag, sizeof(flag)) : -22 /* EINVAL */;
			if (ret >= 0 && *length < (uint64_t) ret + 3)
				ret = -34 /* ERANGE */;
			if (ret >= 0)
			{
				snprintf((char*) asked[2], *length, "q/%.*s", (int) ret, flag);
				*length = ret + 3;
				ret = 0;
			}
		}
		else if (args[0] && strcmp((const char*) args[0], "Quarantine") == 0 && args[1] == 0x59 && args[2])
		{
			// ... and set (qtn_file_apply_to_mount_point: the disk images' helper, when it has mounted a flagged one): the
			// folder, the text's length, the text. Only for who mounted it, and for root; by the same rules as a file's.
			const uint64_t* asked = (const uint64_t*) args[2];
			const char* text = (const char*) asked[2];
			long length = text && asked[1] <= 1024 ? (long) strnlen(text, asked[1]) - 2 : 0, none[9] = {};
			long user = bsd(25 /* geteuid */, none);
			struct volume v;
			char blocks[64], changed[1200], had[1200];
			long look[9] = { (long) asked[0], (long) &v };
			if (!asked[0] || length <= 0 || memcmp(text, "q/", 2) != 0)
				ret = -22 /* EINVAL */;
			else if (as_the_kernel(345 /* statfs64 */, look) == 0 && strcmp(v.kind, "nullfs") == 0)
				ret = 0; // (a view shows the flags of what it views)
			else if (!volume_of((const char*) asked[0], -1, &v, blocks))
				ret = -45 /* ENOTSUP */;
			else if (user != 0 && (uint32_t) user != v.owner)
				ret = -1 /* EPERM */;
			else
			{
				long was = volume_flag((const char*) asked[0], -1, had, sizeof(had) - 1);
				had[was > 0 ? was : 0] = 0;
				length = quarantine_set(text + 2, had, changed, sizeof(changed));
				long given[9] = { (long) blocks, (long) DISK_FLAG, (long) changed, length, 0, 0 };
				ret = as_the_kernel(236 /* setxattr */, given) < 0 ? -5 /* EIO */ : 0;
			}
		}
		else if (args[0] && strcmp((const char*) args[0], "Quarantine") == 0 && args[1] == 0x57 && args[2])
		{
			// This process's own flag, from now on (qtn_proc_apply_to_self): the name at +8, the flags at +0x40. The "2",
			// under which it may set no file's flag, stays once it is there; and one that asks for none keeps what it has.
			const uint64_t* asked = (const uint64_t*) args[2];
			snprintf(quarantine.agent, sizeof(quarantine.agent), "%.255s", asked[1] ? (const char*) asked[1] : "");
			if (asked[8] & 7)
				__atomic_store_n(&quarantine.flags, ((uint32_t) asked[8] & 7) | (quarantine.flags & 2), __ATOMIC_RELEASE);
			ret = 0;
		}
		else if (args[0] && strcmp((const char*) args[0], "Quarantine") == 0 && args[1] == 0x54 && args[2])
		{
			// ... and asked for (qtn_proc_init_with_self). ENOATTR: it has none
			uint64_t* asked = (uint64_t*) args[2];
			ret = quarantine.flags ? 0 : -93 /* ENOATTR */;
			if (quarantine.flags)
			{
				// (a length and the room for it, three times: the name, two more that nobody sets here; then the flags)
				snprintf((char*) asked[1], 256, "%s", quarantine.agent);
				asked[0] = strlen(quarantine.agent);
				asked[2] = asked[4] = 0;
				asked[6] = quarantine.flags;
			}
		}
		else if (args[0] && strcmp((const char*) args[0], "AMFI") == 0 && args[1] == 0x5f && args[2])
		{
			// amfi_interface_cdhash_in_trustcache: is a program (the hash of its code directory) one of the
			// system's own? What is asked: the hash, its length, then where the answer goes.
			// (containermanagerd otherwise calls its callers' signatures invalid.)
			const uint64_t* asked = (const uint64_t*) args[2];
			*(uint64_t*) ((char*) args[2] + 0x10) = is_the_systems((const uint8_t*) asked[0], asked[1]);
			ret = 0;
		}
		else
		{
			ret = bsd(nr, args);
			// the sandbox: none here. A program that applies its profile (and stops if it cannot) is told it has.
			// (not its call 4, a process's container: "it has one, with no path" is what success with nothing written
			// says to dirhelper, which then answers no directory at all, and WindowServer ends for want of one)
			// (Darling answers some of the policy's calls itself, with 0 and nothing written: those come here too)
			if ((ret == -45 /* ENOTSUP */ || ret == 0) && args[0] && strcmp((const char*) args[0], "Sandbox") == 0 && args[1] != 4)
			{
				ret = 0;
				// (its calls 0 and 1 apply a profile to this process; call 2 asks whether a process may do something,
				// 0 for yes, and with no operation named, whether the process (the second word) is in a sandbox at all,
				// 1 for yes.
				// libxpc ends an XPC service whose bundle asks for a sandbox and that is not in one after applying
				// it ("XPC service requested sandbox, but is not sandboxed!"): the wallpaper's and the widgets'
				// extensions. So a process that applied a profile says it is in one.)
				static bool applied;
				const uint64_t* check = (const uint64_t*) args[2];
				if (args[1] == 0 || args[1] == 1)
				{
					applied = true;
					// (what is given: the profile, its length, the container's path, its length)
					const uint64_t* given = (const uint64_t*) args[2];
					bool named = args[1] == 0 && given && given[2] && given[3] && given[3] < 1024 && *(const char*) given[2] == '/';
					keep_container(named ? (const char*) given[2] : NULL, named ? strnlen((const char*) given[2], given[3]) : 0);
					char where[1025] = "";
					if (named)
						memcpy(where, (const char*) given[2], strnlen((const char*) given[2], given[3]));
					if (strstr(where, "/Library/Containers/")) // (an app's; the system's own services have none, or one elsewhere)
						quarantine_sandbox();
				}
				else if (args[1] == 2 && check && check[0] && !check[2])
				{
					// (another process is asked about too: cfprefsd keeps the settings of one in a sandbox in its container)
					char container[1024];
					bool itself = check[1] == 0 || (pid_t) check[1] == getpid();
					if ((itself && applied) || container_of(itself ? getpid() : (long) (int) check[1], container, sizeof(container)) >= 0)
						*(uint64_t*) check[0] = 1; // (the answer goes where the first word points; the call itself returns 0)
				}
				else if (args[1] == 2 && check && check[0] && check[2] && check[4] && strncmp((const char*) check[2], "user-preference-", 16) == 0)
				{
					// May it use the user's own settings of a domain (the fifth word)? cfprefsd asks before each use, and
					// where the answer is no (1), as a Mac's is for a sandboxed app's own settings, keeps them in its
					// container. Told yes, it kept them in ~/Library/Preferences. (No for those alone: what else a
					// profile allows isn't read here. A container's name is its app's bundle identifier.)
					char container[1024];
					const char* domain = (const char*) check[4];
					size_t length = strnlen(domain, sizeof(container));
					if (length && container_of(check[1] ? (long) (int) check[1] : getpid(), container, sizeof(container)) > 0)
					{
						const char* in = strstr(container, "/Library/Containers/");
						if (in && strncmp(in + 20, domain, length) == 0 && in[20 + length] == '/')
							*(uint64_t*) check[0] = 1;
					}
				}
				else if (args[1] == 2 && check && check[0] && check[2] && (check[5] & 0x10000000) && check[9])
					*(uint64_t*) check[9] = 0; // (whose approval it takes, a name and its length: nobody's. Left as it was, SecTranslocate read an empty name, and refused.)
				// (its call 5 issues an extension: a token, a string that lets another process past its sandbox for
				// one path or service. What is asked: the class, the type, the path or name, flags, then the buffer
				// (0x3ff0 bytes, not cleared) for the token. With no sandbox a token opens nothing and needs to
				// prove nothing, but it must be there: secinitd sends a program the token of its container, and
				// libsecinit stops a program whose reply has none. Written in the kernel's form, the hash zero.)
				const uint64_t* asked = (const uint64_t*) args[2];
				if (args[1] == 5 && asked && asked[4])
				{
					const char* class = asked[0] ? (const char*) asked[0] : "";
					const char* what = asked[1] != 3 && asked[2] ? (const char*) asked[2] : "";
					snprintf((char*) asked[4], 0x3ff0,
						"%064d;00;00000000;00000000;00000000;%016zx;%s;01;01000004;0000000000000002;01;%s",
						0, strlen(class), class, what);
				}
			}
			// Its call 4: a process's container. What is asked: the process, its version (for an audit token; else 0),
			// the buffer, its size. ENOTSUP stays the answer for a process without one (see above).
			const uint64_t* whose = (const uint64_t*) args[2];
			if (args[0] && strcmp((const char*) args[0], "Sandbox") == 0 && args[1] == 4 && whose && whose[2])
			{
				char container[1024];
				long length = container_of(whose[0] ? (long) (int) whose[0] : getpid(), container, sizeof(container));
				if (length > 0)
				{
					if (whose[3] > (uint64_t) length)
						memcpy((void*) whose[2], container, length + 1);
					ret = whose[3] > (uint64_t) length ? 0 : -34 /* ERANGE */;
				}
			}
			// Quarantine (the policy behind downloaded files' flags): not a policy that Darling has; nothing is
			// quarantined here, and cfprefsd ends when asking fails.
			if (ret == -103 /* ENOPOLICY */ && args[0] && strcmp((const char*) args[0], "Quarantine") == 0)
				ret = 0;
			if (verbose && ret < 0 && args[0])
				LOG("applehost[%d]: policy \"%.24s\" call %ld = %ld\n", trace_pid, (const char*) args[0], args[1], ret);
		}
		break;
	case 55: // reboot(how, message): who asks for the system's end is said in the last words
	{
		char program[160] = "?";
		long fd = linux_syscall(-100, (long) "/proc/self/cmdline", 0, 0, 0, 0, 56 /* openat */);
		long n = fd >= 0 ? linux_syscall(fd, (long) program, sizeof(program) - 1, 0, 0, 0, 63 /* read */) : 0;
		if (fd >= 0)
			linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
		for (long i = 0; i + 1 < n; i++)
			if (!program[i])
				program[i] = ' ';
		program[n > 0 ? n : 1] = 0;
		last_words("process %ld (%s) calls reboot(0x%lx), from 0x%llx\n", linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), program, args[0],
			(unsigned long long) (mc->x[30] & 0x0000ffffffffffffull));
		ret = bsd(nr, args);
		break;
	}
	case 520: // terminate_with_reason(pid, reason namespace, reason code, payload, payload size, reason string, flags)
	{
		// How launchd ends a job it boots out, and CoreSimulator shuts a simulator down by having launchd boot out the
		// job that is the simulator's launchd_sim. The emulation has no such call (ENOTSUP): "could not terminate
		// service: 45: Operation not supported", then "Service did not exit 9 seconds after SIGKILL", the device stayed
		// "Shutting Down" with every process of it, and an xcodebuild that had booted the simulator never ended.
		// XNU sends SIGKILL with the reason attached, or the signal the reason names (namespace OS_REASON_SIGNAL, 2).
		// The reason itself, which a crash report would show, is dropped.
		long as_kill[9] = { args[0], args[1] == 2 && args[2] > 0 && args[2] < 32 ? args[2] : 9, 1 };
		ret = bsd(37 /* kill */, as_kill);
		break;
	}
	case 37: // kill(pid, signal, posix)
		// (who ends the system: a SIGTERM or SIGKILL for process 1, for the caller's whole group or for everyone, said
		// in the last words. launchd takes a SIGTERM for "System shutdown initiated by kernel" and shuts down.)
		if ((args[1] == 15 || args[1] == 9) && args[0] <= 1)
		{
			char program[160] = "?";
			long fd = linux_syscall(-100, (long) "/proc/self/cmdline", 0, 0, 0, 0, 56 /* openat */);
			long n = fd >= 0 ? linux_syscall(fd, (long) program, sizeof(program) - 1, 0, 0, 0, 63 /* read */) : 0;
			if (fd >= 0)
				linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
			for (long i = 0; i + 1 < n; i++)
				if (!program[i])
					program[i] = ' ';
			program[n > 0 ? n : 1] = 0;
			last_words("process %ld (parent %ld, group %ld; %s) sends signal %ld to %ld, from 0x%llx\n", linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */),
				linux_syscall(0, 0, 0, 0, 0, 0, 173 /* getppid */), linux_syscall(0, 0, 0, 0, 0, 0, 155 /* getpgid */), program, args[1], args[0],
				(unsigned long long) (mc->x[30] & 0x0000ffffffffffffull));
		}
		// launchd ends what is left of a job by its process group, which it reads when the job's process is gone;
		// for one that has just crashed (netbiosd, some boots) the group read is 0, and `kill(0, SIGTERM)` is
		// launchd's own group: itself and every daemon it started. "System shutdown initiated by kernel - launchd
		// got a SIGTERM", six seconds into one boot in thirty. There is no group 0 to end: no such process.
		if (process_one && args[0] == 0)
		{
			ret = -3; // ESRCH
			break;
		}
		ret = bsd(nr, args);
		break;
	case SYS_pipe:
	case 148: // pipe2(descriptors, flags), Darwin 27's: its stub takes them from the registers too (it stored x1, the
	          // flags, as the second descriptor when only the array was filled)
	{
		// XNU answers both descriptors in registers
		int fds[2] = { -1, -1 };
		args[0] = (long) fds;
		ret = bsd(nr, args);
		if (ret >= 0)
		{
			ret = fds[0];
			mc->x[1] = fds[1];
		}
		break;
	}
	case 27:  // recvmsg(fd, message, flags)
	case 401: // recvmsg_nocancel
	case 29:  // recvfrom(fd, buffer, length, flags, address, address's length)
	case 403: // recvfrom_nocancel
	{
		// The sender's address goes into the caller's memory. Where that is not memory it may write, a Mac hands over
		// the datagram and leaves the address out (no EFAULT). The emulation writes there itself, and a write to
		// nothing ends the process: such a call is made without the address. tools/calls/recv-fault.c
		if ((nr == 27 || nr == 401) && args[1] && writable((uint64_t) args[1], 48))
		{
			uint64_t* header = (uint64_t*) args[1];
			uint64_t name = header[0];
			uint32_t length = (uint32_t) header[1];
			if (name && length && !writable(name, length))
			{
				if (verbose)
					LOG("applehost[%d]: bsd %ld: the place for the sender's address, 0x%llx (%u bytes), is not writable memory: left out\n",
						trace_pid, nr, (unsigned long long) name, length);
				uint64_t copy[6];
				memcpy(copy, header, sizeof(copy));
				copy[0] = 0;
				copy[1] &= ~0xffffffffull;
				long saved = args[1];
				args[1] = (long) copy;
				ret = bsd(nr, args);
				args[1] = saved;
				// (what the call gives back in the header: the control's length and the flags)
				((uint32_t*) header)[10] = ((const uint32_t*) copy)[10];
				((uint32_t*) header)[11] = ((const uint32_t*) copy)[11];
				break;
			}
		}
		else if ((nr == 29 || nr == 403) && args[4] && args[5] && writable((uint64_t) args[5], 4)
			&& *(const uint32_t*) args[5] && !writable((uint64_t) args[4], *(const uint32_t*) args[5]))
		{
			if (verbose)
				LOG("applehost[%d]: bsd %ld: the place for the sender's address, 0x%lx, is not writable memory: left out\n", trace_pid, nr, (long) args[4]);
			long saved[2] = { args[4], args[5] };
			args[4] = args[5] = 0;
			ret = bsd(nr, args);
			args[4] = saved[0];
			args[5] = saved[1];
			break;
		}
		ret = bsd(nr, args);
		break;
	}
	case SYS_fork:
	case SYS_vfork:
	{
		// A signal waits until the child is one: its handler, run in the child before the child's thread has its entry
		// below, had no thread register to switch to, or 0 (juicebox#187). Not the signals of a fault, nor SIGSYS (4, 5,
		// 7, 8, 11, 31): they cannot wait.
		unsigned long held = ~((1ul << 3) | (1ul << 4) | (1ul << 6) | (1ul << 7) | (1ul << 10) | (1ul << 30)), before = 0;
		linux_syscall(0 /* SIG_BLOCK */, (long) &held, (long) &before, 8, 0, 0, LINUX_NR_rt_sigprocmask);
		ret = bsd(nr, args);
		if (ret == 0)
		{
			// the child: its one thread has a new Linux ID, and XNU says "child" in x1
#ifdef APPLEHOST_ONE_IMAGE
			// (and the locks its parent's other threads held are nobody's: applehost-libc.c)
			extern void lock_forked(void);
			lock_forked();
#endif
			// (a parent's thread may have been publishing: not a forked child's business. A vfork's child shares its
			// parent's memory, and the parent's other threads with it: left as it is)
			if (nr == SYS_fork)
				time_of_day_publishing = 0;
			long tid = linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid);
			struct thread_entry* child = thread_entry(tid, true);
			child->native_tp = t->native_tp;
			child->apple_tsd = t->apple_tsd;
			child->kernel_tsd = t->kernel_tsd;
			child->host_stack = t->host_stack;
			child->host_bottom = t->host_bottom;
			mc->x[1] = 1;
		}
		else if (ret > 0)
			mc->x[1] = 0;
		linux_syscall(2 /* SIG_SETMASK */, (long) &before, 0, 8, 0, 0, LINUX_NR_rt_sigprocmask);
		break;
	}
	case 116: // gettimeofday(time, zone, the mach time of that moment)
		// XNU says both clocks at once, and libdispatch's timer thread takes this mach time for "now" when it
		// wakes: in the program's ticks (see apple_ticks). In nanoseconds every timer on the uptime and the
		// continuous clock looked long overdue and ran at once.
		ret = bsd(nr, args);
		if (ret >= 0 && args[2])
			*(uint64_t*) args[2] = apple_ticks(mach_absolute_time());
		if (ret >= 0)
			publish_time_of_day();
		break;
	default:
		// (Process 1's stderr used to be pointed at the trace around the calls a thread waits in, to catch what the
		// emulation says before it gives up. A workqueue thread that ends in such a call never came back to close
		// the descriptor it had saved: one leaked a thread, and launchd died of it at some sixteen thousand.)
		if (nr == 305 && verbose && (args[6] || args[7]))
		{
			// (how long a condition wait with a time took, beside the time it was given)
			uint64_t before = mach_absolute_time();
			ret = bsd(nr, args);
			LOG("applehost:   cvwait of %ld s %ld ns took %llu ns\n", args[6], args[7], (unsigned long long) (mach_absolute_time() - before));
			break;
		}
		if (nr == 361)
		{
			// bsdthread_terminate, the thread's last call, which does not come back: its entry is given back as the
			// very last thing before it, and nothing here reads the entry after (another thread may have it by
			// then; the emulation ends this one on the stack it is on, with the thread register it has). Should
			// the call come back all the same (refused: libpthread then stops the process), the thread has its
			// entry again if no other took it, and is ended here if one did.
			const struct thread_entry kept = *t;
			// (the emulation's alternate signal stack for this thread, which nothing unmapped: signals from here
			// to the thread's end are taken on the stack it is on)
			if (kernel->thread_exit)
				kernel->thread_exit();
			thread_release(t);
			ret = bsd(nr, args);
			long expected = -1;
			if (!__atomic_compare_exchange_n(&t->tid, &expected, kept.tid, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
				linux_syscall(0, 0, 0, 0, 0, 0, 93 /* exit: this thread */);
			t->native_tp = kept.native_tp;
			t->apple_tsd = kept.apple_tsd;
			t->kernel_tsd = kept.kernel_tsd;
			t->port = kept.port;
			t->wq_self = kept.wq_self;
			t->wq_stack = kept.wq_stack;
			t->host_stack = kept.host_stack;
			t->host_bottom = kept.host_bottom;
			t->pid = kept.pid;
			break;
		}
		ret = bsd(nr, args);
		break;
	}
	if (verbose && !trace_terse && nr == 92 && args[1] == 50 && ret == 0 && args[2])
		LOG("applehost:   F_GETPATH(%ld) = \"%s\"\n", args[0], (const char*) args[2]);
	if (verbose && !trace_terse && nr == 441 && args[0])
		LOG("applehost:   guarded_open_np \"%s\" (flags 0x%lx)\n", (const char*) args[0], args[3]);
	if (nr == 197 && (args[2] & 5) == 5 && !(args[2] & 2) && (int) args[4] >= 0 && ret > 0 && args[1] >= 0x1000
		&& *(const uint32_t*) ret == MH_MAGIC_64)
	{
		// An image outside the cache that Apple's dyld maps (a bundle, a framework of an application): its
		// instructions get the rewrites the cache's got when it was baked, as the program's own did when it was
		// loaded. (Metal's plugin for the GPU reads its thread's data through the register Linux leaves zero.)
		const struct mach_header_64* image = (const struct mach_header_64*) ret;
		const struct load_command* lc = (const struct load_command*) (image + 1);
		for (uint32_t i = 0; i < image->ncmds && (uint64_t) ((const char*) lc - (const char*) image) + sizeof(struct segment_command_64) <= (uint64_t) args[1]; i++,
			lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
		{
			const struct segment_command_64* seg = (const struct segment_command_64*) lc;
			if (lc->cmd != LC_SEGMENT_64 || strcmp(seg->segname, "__TEXT") != 0)
				continue;
			if (seg->vmsize <= (uint64_t) args[1])
				patch_image_text(image, (uint64_t) ret - seg->vmaddr);
			break;
		}
	}
	if (changed_page_count && ((nr == 197 && ret > 0 && (args[3] & 0x10 /* MAP_FIXED */)) || (nr == SYS_munmap && ret == 0)))
		changed_pages_again((uint64_t) args[0], (uint64_t) args[1], true);
	if (changed_count && nr == 197 && ret > 0 && !(args[3] & 0x1000 /* MAP_ANON */) && (args[3] & 0x10) && (int) args[4] >= 0)
	{
		// (dyld maps a library's segments one by one, each to its place)
		const struct signature* is = changed_file((int) args[4]);
		if (is)
			changed_pages_close(is, (uint64_t) ret, (uint64_t) args[1], (uint64_t) args[5]);
	}
	if (verbose && !trace_terse && (nr == 220 || nr == 228 || nr == 476) && args[nr == 476 ? 2 : 1])
	{
		// getattrlist, fgetattrlist, getattrlistat: what was asked (common, volume, directory, file, fork) and how
		// the answer starts
		const uint32_t* asked = (const uint32_t*) args[nr == 476 ? 2 : 1];
		const uint32_t* got = (const uint32_t*) args[nr == 476 ? 3 : 2];
		LOG("applehost:   getattrlist: common 0x%x volume 0x%x dir 0x%x file 0x%x fork 0x%x, options 0x%lx = %ld: %x %x %x %x %x %x %x %x\n", asked[1], asked[2],
			asked[3], asked[4], asked[5], args[nr == 476 ? 5 : 4], ret, ret == 0 && got ? got[0] : 0, ret == 0 && got ? got[1] : 0, ret == 0 && got ? got[2] : 0,
			ret == 0 && got ? got[3] : 0, ret == 0 && got ? got[4] : 0, ret == 0 && got ? got[5] : 0, ret == 0 && got ? got[6] : 0, ret == 0 && got ? got[7] : 0);		if (ret == 0 && got && asked[2] && args[nr == 476 ? 4 : 3] >= 96)
			LOG("applehost:   getattrlist: room %ld; %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x\n", args[nr == 476 ? 4 : 3], got[8], got[9], got[10], got[11],
				got[12], got[13], got[14], got[15], got[16], got[17], got[18], got[19], got[20], got[21], got[22], got[23]);
	}
	if ((nr == 374 || nr == 375) && ret > 0 && args[3])
	{
		// (... and out of what the call itself answers)
		struct kevent_qos* out = (struct kevent_qos*) args[3];
		long kept = 0;
		for (long i = 0; i < ret; i++)
		{
			if (!(out[i].flags & 0x4000 /* EV_ERROR */) && source_deleted(&out[i]))
				continue;
			if (kept != i)
				out[kept] = out[i];
			kept++;
		}
		ret = kept;
	}
	if (verbose && !trace_terse && (nr == 374 || nr == 375))
	{
		// kevent_qos / kevent_id: what was registered and what came back (an EV_ERROR's data is its errno)
		const struct kevent_qos* in = (const struct kevent_qos*) args[1];
		const struct kevent_qos* out = (const struct kevent_qos*) args[3];
		for (long i = 0; in && i < args[2] && i < 8; i++)
			LOG("applehost:   kevent in: ident 0x%llx filter %d flags 0x%x fflags 0x%x data %lld\n", in[i].ident, in[i].filter, in[i].flags, in[i].fflags, in[i].data);
		for (long i = 0; out && i < ret && i < 8; i++)
			LOG("applehost:   kevent out: ident 0x%llx filter %d flags 0x%x fflags 0x%x data %lld\n", out[i].ident, out[i].filter, out[i].flags, out[i].fflags, out[i].data);
	}
	if (verbose && !trace_terse)
		LOG("applehost: bsd %ld = %ld\n", nr, ret);
	else if (trace_terse && ret < 0 && ret >= -4095 && ret != -2 && ret != -35 && ret != -4 && ret != -60 && ret != -93 && ret != -62)
		LOG("applehost[%d]: bsd %ld = %ld\n", trace_pid, nr, ret); // an error other than the everyday ones
	if ((nr == SYS_ulock_wait || nr == SYS_ulock_wake || nr == SYS_ulock_wait2) && (args[0] & ULF_NO_ERRNO))
	{
		// XNU's answer to these with ULF_NO_ERRNO: the error, negative, as the call's value (no carry)
		mc->x[0] = ret;
		mc->pstate &= ~PSTATE_C;
		return;
	}
	// (a process launchd made by fork is launchd's to wait for, like one it spawned)
	if (process_one && (nr == 2 || nr == 66))
	{
		if (ret > 0 && linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */) == 1)
			note_started(ret);
		__atomic_sub_fetch(&launchd_starting, 1, __ATOMIC_RELEASE);
	}
	answer(mc, ret);
}

static void backtrace_of_call(long nr, const struct linux_mcontext* mc);

// A system call of Apple's code, its registers in `mc`: from the trap (sigsys, with the signal's context) or from a
// stub's own call (direct_call: uc is NULL, and there is no signal frame whose mask and stack would be put back).
// A call of a program that has a quarantine flag of its own, or is in the App Sandbox (every other never comes here).
static __attribute__((noinline)) void quarantined_syscall(struct linux_mcontext* mc, struct thread_entry* t)
{
	long nr = (int) mc->x[16];
	long args[9];
	memcpy(args, &mc->x[0], 9 * sizeof(long));
	if (nr >= 236 && nr <= 239) // setxattr, fsetxattr, removexattr, fremovexattr
	{
		long refused = quarantine_refuses(nr, args);
		if (refused)
		{
			answer(mc, refused);
			return;
		}
	}
	const int where = nr == 59 || nr == 380 ? 2 : 4; // execve, __mac_execve; posix_spawn
	const bool starts = nr == 59 || nr == 380 || nr == 244;
	const char* few[258];
	const char** with = few;
	size_t room = 0;
	char variable[sizeof(QUARANTINE_VARIABLE) + sizeof(quarantine.agent) + 16];
	if (starts)
	{
		const char* const* environment = (const char* const*) args[where];
		size_t n = 0;
		while (environment && environment[n])
			n++;
		if (n + 2 > sizeof(few) / sizeof(few[0]))
		{
			room = (n + 2) * sizeof(char*);
			long at = linux_syscall(0, room, 3 /* read and write */, 0x22 /* private, anonymous */, -1, 0, 222 /* mmap */);
			if (at < 0 && at > -4096)
			{
				answer(mc, -12 /* ENOMEM */);
				return;
			}
			with = (const char**) at;
		}
		size_t kept = 0;
		for (size_t i = 0; i < n; i++)
			if (strncmp(environment[i], QUARANTINE_VARIABLE, sizeof(QUARANTINE_VARIABLE) - 1) != 0) // (one of the program's own making)
				with[kept++] = environment[i];
		snprintf(variable, sizeof(variable), QUARANTINE_VARIABLE "%x;%d;%s", quarantine.flags, quarantine.sandboxed, quarantine.agent);
		with[kept] = variable;
		with[kept + 1] = NULL;
		mc->x[where] = (uint64_t) with;
	}
	struct quarantine_call call;
	quarantine_before(nr, args, &call);
	unix_syscall(mc, t);
	if (starts) // (only the answer changes the registers: x0, and x1 of fork's child)
	{
		mc->x[where] = args[where];
		if (room)
			linux_syscall((long) with, room, 0, 0, 0, 0, 215 /* munmap */);
	}
	else if (call.kind)
		quarantine_after(args, mc->pstate & PSTATE_C ? -1 : (long) mc->x[0], &call);
}

__attribute__((used, noinline)) static void serve(struct linux_mcontext* mc, void* uc, long tid, struct thread_entry* t)
{
	if (!t)
	{
		// A process forked inside the emulation (posix_spawn's child, between its fork and its exec) has one thread,
		// with a new Linux ID, and is not told here as fork's child is. It makes no call of Apple's code as a rule;
		// when it does (a signal's handler run there, a callback), it is the thread that forked: the one whose TSD
		// the thread register still holds. Ended instead, as an unknown thread, a job launchd had just started was
		// gone with status 1 before it began, and one boot in some twenty went down with it.
		uint64_t tp = get_tp();
		for (unsigned i = 0; i < THREADS && !t; i++)
		{
			if (threads[i].tid > 0 && threads[i].apple_tsd == tp && tp)
			{
				struct thread_entry* child = thread_entry(tid, true);
				if (child)
				{
					child->native_tp = threads[i].native_tp;
					child->apple_tsd = threads[i].apple_tsd;
					child->kernel_tsd = threads[i].kernel_tsd;
					child->host_stack = threads[i].host_stack;
					child->host_bottom = threads[i].host_bottom;
					t = child;
					static int said;
					if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 4)
						last_words("process %ld: call %d from a forked child's thread (Linux thread %ld, pc 0x%llx): taken for the thread that forked\n",
							linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), (int) mc->x[16], tid, (unsigned long long) mc->pc);
				}
			}
		}
	}
	if (!t)
	{
		// And a thread of the kernel side's own (Darling's libpthread: its helpers, which no hook adopts) now and then
		// makes a call through Apple's library, whose `close` or `write` its code was bound to: fseventsd's and the
		// display daemon's did within seconds of some boots, one in twenty-five, and ended as unknown threads their
		// processes went and the boot with them. Such a thread has one thread register for both sides: its call is
		// served with that, nothing switched.
		struct thread_entry* own = thread_entry(tid, true);
		if (own)
		{
			own->native_tp = own->apple_tsd = get_tp();
			own->kernel_tsd = NULL;
			own->wq_self = own->wq_stack = 0;
			t = own;
			static int said_own;
			if (__atomic_fetch_add(&said_own, 1, __ATOMIC_RELAXED) < 2)
				last_words("process %ld: call %d from a thread of the kernel side's own (Linux thread %ld, pc 0x%llx, lr 0x%llx): served as it is\n",
					linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), (int) mc->x[16], tid, (unsigned long long) mc->pc,
					(unsigned long long) (mc->x[30] & 0x0000ffffffffffffull));
		}
	}
	if (!t)
	{
		LOG("applehost: a system call from a thread applehost does not know (Linux thread %ld)\n", tid);
		{
			// (which program, whose child, how many threads the table knows, what the thread register holds)
			char program[160] = "?";
			long fd = linux_syscall(-100, (long) "/proc/self/cmdline", 0, 0, 0, 0, 56 /* openat */);
			long n = fd >= 0 ? linux_syscall(fd, (long) program, sizeof(program) - 1, 0, 0, 0, 63 /* read */) : 0;
			if (fd >= 0)
				linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
			for (long i = 0; i + 1 < n; i++)
				if (!program[i])
					program[i] = ' ';
			program[n > 0 ? n : 1] = 0;
			int known = 0;
			for (unsigned i = 0; i < THREADS; i++)
				known += threads[i].tid > 0;
			last_words("process %ld (parent %ld; %s): a system call (%d) from a thread applehost does not know (Linux thread %ld; %d known; thread register 0x%llx), pc 0x%llx lr 0x%llx: the process is ended\n",
				linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), linux_syscall(0, 0, 0, 0, 0, 0, 173 /* getppid */), program, (int) mc->x[16], tid, known,
				(unsigned long long) get_tp(), (unsigned long long) mc->pc, (unsigned long long) (mc->x[30] & 0x0000ffffffffffffull));
		}
		linux_syscall(1, 0, 0, 0, 0, 0, 94); // exit_group
	}
	set_tp(t->native_tp);
	// The thread's QoS, which the emulation reads from "its TSD", copied from Apple's: only for the one call that
	// reads it, workq_kernreturn (a workqueue thread as it parks). Not at every call: a thread that is ending still
	// makes calls after it has said so (the unlock of libpthread's list of threads, which may wake a waiter:
	// ulock_wake; then bsdthread_terminate), and a joiner that came by in between has unmapped the thread's
	// pthread_t by then, its TSD with it. A kernel does not read a thread's memory to serve those; read here, a
	// process died of signal 11 with nothing said: clang, one compile in a few hundred (bsdthread_terminate, left
	// out first), and tools/threads/churn.c two runs in six once starting a thread got quicker (ulock_wake).
	if ((int) mc->x[16] == 368)
		mirror_tsd(t);
	if (verbose && !trace_terse)
		backtrace_of_call((int) mc->x[16], mc);
	// the call in progress (a signal's handler that ran over one can make calls of its own: the outer one is back after)
	const void* outer_call = t->in_call;
	void* outer_uc = t->call_uc;
	t->in_call = mc;
	t->call_uc = uc;
	// a stub's call that dscbake's shared code made as the trap (svc #0x80; br x17, x17 the stub's return): it goes
	// on where br x17 would take it, so that the call's registers are the stub's, as on a Mac (a debugger's frame 0
	// in libsystem_kernel, not in the shared code). A restart (pc - 4) then makes it again from the stub's own site.
	// (the word after the svc is read only when it is on the svc's own page: the next one may not be readable)
	if (uc && (mc->pc & 0xfff) != 0 && ((const uint32_t*) mc->pc)[-1] == 0xd4001001 /* svc #0x80 */ && ((const uint32_t*) mc->pc)[0] == 0xd61f0220 /* br x17 */)
		mc->pc = mc->x[17];
	int probe = -1;
	for (int i = 0; i < 4; i++)
		if (probe_addresses[i] && mc->pc - 4 == probe_addresses[i])
			probe = i;
	if (probe >= 0 && uc)
	{
		uint32_t probe_instruction = probe_instructions[probe];
		LOG("applehost[%d]: probe at 0x%llx:\n", trace_pid, probe_addresses[probe]);
		LOG("applehost:   x0 %llx %llx %llx %llx %llx %llx %llx %llx\n", mc->x[0], mc->x[1], mc->x[2], mc->x[3], mc->x[4], mc->x[5], mc->x[6], mc->x[7]);
		long mem = linux_syscall(-100, (long) "/proc/self/mem", 0x80000 /* O_CLOEXEC */, 0, 0, 0, 56);
		for (int r = 0; r <= 28; r++)
		{
			char text[81];
			long n = mem >= 0 ? linux_syscall(mem, (long) text, 80, (long) mc->x[r], 0, 0, 67) : -1;
			if (n < 8)
				continue;
			text[80] = 0;
			int printable = 0;
			while (printable < 80 && text[printable] >= 32 && text[printable] < 127)
				printable++;
			if (printable >= 4 && text[printable] == 0)
				LOG("applehost[%d]: probe: x%d -> \"%s\"\n", trace_pid, r, text);
		}
		for (int i = 0; i < probe_field_count && mem >= 0; i++)
		{
			uint64_t pointer = 0;
			char text[81] = { 0 };
			long n = linux_syscall(mem, (long) &pointer, 8, (long) (mc->x[probe_fields[i].reg] + probe_fields[i].off1), 0, 0, 67);
			if (n == 8 && probe_fields[i].off2 >= 0)
				n = linux_syscall(mem, (long) &pointer, 8, (long) (pointer + probe_fields[i].off2), 0, 0, 67);
			if (n == 8 && pointer)
				linux_syscall(mem, (long) text, 80, (long) pointer, 0, 0, 67);
			LOG("applehost[%d]: probe: [x%d + 0x%lx]%s = 0x%llx \"%s\"\n", trace_pid, probe_fields[i].reg, probe_fields[i].off1,
				probe_fields[i].off2 >= 0 ? " ->" : "", pointer, text);
			// (the watched string, found by the probe: watched at this address from here on, call by call)
			size_t whole = strlen(watch_pattern) - (watch_pattern[0] && watch_pattern[strlen(watch_pattern) - 1] == '$');
			if (whole && strlen(text) == whole && memcmp(text, watch_pattern, whole) == 0)
			{
				watch_at[0] = pointer;
				watch_found = 1;
				watch_direct = true;
			}
		}
		if (mem >= 0)
			linux_syscall(mem, 0, 0, 0, 0, 0, 57);
		// the instruction that was there: mov xD, xS
		mc->x[probe_instruction & 31] = mc->x[(probe_instruction >> 16) & 31];
		linux_syscall(0, 0, (long) ((char*) uc + UC_SIGMASK), 8, 0, 0, LINUX_NR_rt_sigprocmask);
		*(unsigned long*) ((char*) uc + UC_SIGMASK) &= ~(1ul << (LINUX_SIGSYS - 1));
		set_tp(t->apple_tsd);
		return;
	}
	int nr = (int) mc->x[16];
	if ((uint32_t) nr == PLATFORM_SYSCALL)
	{
		switch (mc->x[3])
		{
		case 0: // sys_icache_invalidate(start, length)
			__builtin___clear_cache((char*) mc->x[0], (char*) mc->x[0] + mc->x[1]);
			mc->x[0] = 0;
			break;
		case 1: // sys_dcache_flush
			mc->x[0] = 0;
			break;
		case 2: // thread_set_cthread_self: Apple's side of the thread only
			t->apple_tsd = mc->x[0];
			mc->x[0] = 0;
			break;
		case 3: // thread_get_cthread_self
			mc->x[0] = t->apple_tsd;
			break;
		default:
			LOG("applehost: platform system call %llu is not known\n", mc->x[3]);
			mc->x[0] = -1;
		}
	}
	else if (nr == MACH_ARM_TRAP_ABSTIME || nr == MACH_ARM_TRAP_CONTTIME)
	{
		mc->x[0] = apple_ticks(nr == MACH_ARM_TRAP_ABSTIME ? mach_absolute_time() : mach_continuous_time());
		if (verbose && !trace_terse)
			LOG("applehost: clock trap %d = %llu (called from %llx)\n", nr, mc->x[0], mc->x[30] & 0x7fffffffffull);
	}
	else if (nr < 0)
	{
		long args[9];
		memcpy(args, &mc->x[0], 9 * sizeof(long));
		if (verbose && !trace_terse)
			LOG("applehost: mach %d (%lx, %lx, %lx, %lx)\n", -nr, args[0], args[1], args[2], args[3]);
		// semaphore_timedwait_trap, semaphore_timedwait_signal_trap: the time is two 32-bit numbers, in registers whose
		// upper halves hold what the caller left there (Apple's libdispatch: the other half of its mach_timespec_t).
		// Taken as 64 bits, the wait is over at once ("timed out"), and whatever waits with a timeout spins.
		// mach_port_construct: MPO_TG_BLOCK_TRACKING (0x200: a thread group is told when the port's receiver blocks;
		// WindowServer's session ports ask for it) is not an option of darlingserver's XNU, which refuses the whole
		// call for it. There are no thread groups here: left out.
		uint64_t construct_options[4];
		if (-nr == 24 && args[1] && (((const uint32_t*) args[1])[0] & 0x200))
		{
			memcpy(construct_options, (const void*) args[1], sizeof(construct_options));
			((uint32_t*) construct_options)[0] &= ~0x200u;
			args[1] = (long) construct_options;
		}
		if (-nr == 38)
		{
			args[1] = (uint32_t) args[1];
			args[2] = (uint32_t) args[2];
		}
		if (-nr == 39)
		{
			args[2] = (uint32_t) args[2];
			args[3] = (uint32_t) args[3];
		}
		// mach time from the program, in its ticks (see apple_ticks): mach_wait_until's deadline, mk_timer_arm's
		// and mk_timer_arm_leeway's times
		if (-nr == 90)
			args[0] = (long) apple_nanoseconds((uint64_t) args[0]);
		if (-nr == 93)
			args[1] = (long) apple_nanoseconds((uint64_t) args[1]);
		if (-nr == 95)
		{
			args[2] = (long) apple_nanoseconds((uint64_t) args[2]);
			args[3] = (long) apple_nanoseconds((uint64_t) args[3]);
		}
		if (verbose && !trace_terse && -nr == 24 && args[1])
			LOG("applehost: mach_port_construct: options 0x%x, limit %u, more 0x%llx\n", ((const uint32_t*) args[1])[0], ((const uint32_t*) args[1])[1],
				((const uint64_t*) args[1])[1]);
		if (verbose && -nr == MACH_TRAP_vm_deallocate && (uint64_t) args[1] >= KERNEL_SIDE)
			LOG("applehost[%d]: vm_deallocate frees 0x%lx + 0x%lx (kernel-side addresses)\n", trace_pid, args[1], args[2]);
		if (-nr == MACH_TRAP_vm_deallocate || -nr == MACH_TRAP_vm_protect)
		{
			// XNU takes any range and acts on the pages it touches (Apple's malloc trims its regions by unaligned
			// amounts); the emulation wants whole pages
			uint64_t start = args[1] & ~(HOST_PAGE - 1), end = (args[1] + args[2] + HOST_PAGE - 1) & ~(HOST_PAGE - 1);
			args[1] = start;
			args[2] = end - start;
		}
		if (-nr == MACH_TRAP_vm_allocate && (args[3] & VM_FLAGS_ANYWHERE) && args[1])
			mc->x[0] = low_map((uint64_t*) args[1], args[2], 0, 3);
		else if (-nr == MACH_TRAP_vm_map && (args[4] & VM_FLAGS_ANYWHERE) && args[1])
			mc->x[0] = low_map((uint64_t*) args[1], args[2], args[3], (int) args[5]);
		else if (-nr == MACH_TRAP_mach_msg2)
			mc->x[0] = own_registers(args, mc, uc != NULL, t->port) ? 0 : mach_msg2(args);
		else if (-nr == MACH_TRAP_iokit_user_client)
			mc->x[0] = user_client_trap(args);
		else if (-nr == 89 && args[0])
		{
			// mach_timebase_info: a tick is 125/3 ns
			((uint32_t*) args[0])[0] = 125;
			((uint32_t*) args[0])[1] = 3;
			mc->x[0] = 0;
		}
		else if (-nr == 48 || -nr == 49 || (-nr >= 51 && -nr <= 53))
			mc->x[0] = 0; // macx_swapon, macx_swapoff, macx_triggers, backing store: launchd turns swap on at boot; there is none to turn
		else
		{
			mc->x[0] = mach(-nr, args);
			if (-nr == MACH_TRAP_task_self)
				task_self_name = (uint32_t) mc->x[0];
			// (mk_timer_cancel says when the timer would have gone off: in ticks)
			if (-nr == 94 && mc->x[0] == 0 && args[1])
				*(uint64_t*) args[1] = apple_ticks(*(uint64_t*) args[1]);
		}
		if (verbose && !trace_terse)
			LOG("applehost: mach %d = %llx\n", -nr, mc->x[0]);
	}
	else if (__builtin_expect(quarantine.flags != 0, 0))
		quarantined_syscall(mc, t);
	else
		unix_syscall(mc, t);
	if (!uc)
	{
		t->in_call = outer_call;
		t->call_uc = outer_uc;
		set_tp(t->apple_tsd);
		return;
	}
	// the signal mask the call left (sigprocmask and the like change it) is the one to return with, not the one
	// saved at the trap
	linux_syscall(0, 0, (long) ((char*) uc + UC_SIGMASK), 8, 0, 0, LINUX_NR_rt_sigprocmask);
	// (never with SIGSYS blocked, whatever the call left: the next system call would kill the process)
	*(unsigned long*) ((char*) uc + UC_SIGMASK) &= ~(1ul << (LINUX_SIGSYS - 1));
	// ... and so is the alternate signal stack: Linux's sigreturn puts back the one the trap's frame recorded
	// (uc_stack), so the stack a program set with sigaltstack was gone again the moment the call returned. Its
	// handlers then ran on the interrupted stack. Go's runtime, which sets one for every thread and checks where its
	// handler runs, took a preemption signal that landed in Go code for a signal on a foreign thread and waited for
	// ever for a thread record that only cgo programs have (bazelisk, one run in four: its download "hung").
	if ((int) mc->x[16] == 53 /* sigaltstack */)
	{
		struct { void* sp; int flags; unsigned long size; } now;
		if (linux_syscall(0, (long) &now, 0, 0, 0, 0, 132 /* sigaltstack */) == 0)
		{
			now.flags &= ~1; // (SS_ONSTACK says where this call ran, and is no setting)
			memcpy((char*) uc + UC_STACK, &now, sizeof(now));
		}
	}
	t->in_call = outer_call;
	t->call_uc = outer_uc;
	set_tp(t->apple_tsd);
}

// The emulation runs on a stack of its own, not on the caller's. A call was served on the stack of the thread that
// made it, below the trap's signal frame or the direct call's: 10 KB for a getppid, 29 to 38 KB for anything with a
// path (tools/calls/depth.c), where macOS lets a thread have 16 KB and the kernel uses none of it. A thread with a
// small stack that opened a file wrote past its end. Each thread has a stack that is idle while Apple's code runs:
// the Linux thread's own (512 KB, mldr's pthread_create), which mldr leaves for the thread's Apple stack as it
// starts, and which goes when the thread goes; thread_adopt_hook notes where it is. The first thread, which mldr
// starts on its Apple stack, gets one mapped for it. (Without one, a thread applehost has not met: as before.)
// A call made while the thread is already on that stack (a signal's handler that ran over a call in progress, and
// makes calls of its own) goes on below where it is.

__attribute__((naked, noinline)) static void serve_on(struct linux_mcontext* mc, void* uc, long tid, struct thread_entry* t, uint64_t stack)
{
	__asm__("stp x29, x30, [sp, #-16]!\n"
		"mov x29, sp\n"
		"mov sp, x4\n"
		"bl _serve\n"
		"mov sp, x29\n"
		"ldp x29, x30, [sp], #16\n"
		"ret\n");
}

static void serve_call(struct linux_mcontext* mc, void* uc)
{
	long tid = linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid);
	struct thread_entry* t = thread_entry(tid, false);
	const uint64_t stack = t ? t->host_stack : 0, here = (uint64_t) __builtin_frame_address(0);
	if (stack && !(here <= stack && here > t->host_bottom))
		serve_on(mc, uc, tid, t, stack);
	else
		serve(mc, uc, tid, t);
}

// trap_system_calls' probe of whether this process's filter is applehost's: 1 while it runs, 2 once it was trapped
static volatile int filter_probe;

static void sigsys(int sig, void* info, void* uc)
{
	if (filter_probe == 1)
	{
		filter_probe = 2;
		MCONTEXT(uc)->x[0] = 0;
		return;
	}
	serve_call(MCONTEXT(uc), uc);
}

// Whether a call made from below 2^46 (where Apple's code is) is trapped: true if this process already has
// applehost's filter (from the program that exec'd it). A filter of someone else's (a container's: Docker's default
// profile is one) doesn't trap it. The probe is a getpid from a page of its own at an address below 2^46.
static bool own_filter_present(void)
{
	static const uint32_t code[] = { 0xd2801588 /* mov x8, #172 (getpid) */, 0xd4000001 /* svc #0 */, 0xd65f03c0 /* ret */ };
	static const uint64_t hints[] = { 0x3ff000000000, 0x3fe000000000, 0x200000000000 };
	for (int i = 0; i < 3; i++)
	{
		long page = linux_syscall(hints[i], 4096, 3 /* PROT_READ | PROT_WRITE */,
			0x22 | 0x100000 /* MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE */, -1, 0, LINUX_NR_mmap);
		if (page < 0 || (uint64_t) page != hints[i])
			continue;
		memcpy((void*) page, code, sizeof(code));
		// (the new instructions to the point of unification, then the instruction cache: the Darwin assembler takes
		// no ';' between instructions, it starts a comment)
		__asm__ volatile("dc cvau, %0\n\tdsb ish\n\tic ivau, %0\n\tdsb ish\n\tisb" : : "r"(page) : "memory");
		linux_syscall(page, 4096, 5 /* PROT_READ | PROT_EXEC */, 0, 0, 0, LINUX_NR_mprotect);
		filter_probe = 1;
		((void (*)(void)) page)();
		bool trapped = filter_probe == 2;
		filter_probe = 0;
		linux_syscall(page, 4096, 0, 0, 0, 0, LINUX_NR_munmap);
		return trapped;
	}
	return false; // (no page to probe from: another filter of applehost's costs a few instructions a call)
}

// The calls a stub of Apple's libsystem_kernel makes without the trap (dscbake.c: its svc is a branch to code that
// calls this with the registers as a signal's frame would have them): 1 for a call that is not taken this way, which
// that code then makes as the trap. Taken: calls that answer and come back to their caller with nothing else
// changed, the ones a program makes all day (files, memory, identity). Not taken: whatever starts, ends or switches
// a thread or a process, waits (select, kevent, the ulock and psynch calls, wait4), or concerns signals: those keep
// the signal frame they were written against. Nor anything while the trace is on, which shows calls as traps.
static uint64_t direct_calls[9]; // a bit for each BSD call number
static const uint16_t kDirectCalls[] = {
	3 /* read */, 4 /* write */, 5 /* open */, 6 /* close */, 20 /* getpid */, 24 /* getuid */, 25 /* geteuid */, 33 /* access */,
	39 /* getppid */, 43 /* getegid */, 47 /* getgid */, 54 /* ioctl */, 58 /* readlink */, 73 /* munmap */, 74 /* mprotect */,
	75 /* madvise */, 92 /* fcntl */, 116 /* gettimeofday */, 153 /* pread */, 154 /* pwrite */, 169 /* csops */, 170 /* csops_audittoken */,
	187 /* fdatasync */, 188 /* stat */, 189 /* fstat */, 190 /* lstat */, 196 /* getdirentries */, 197 /* mmap */,
	199 /* lseek */, 202 /* sysctl */, 220 /* getattrlist */, 228 /* fgetattrlist */, 234 /* getxattr */, 235 /* fgetxattr */,
	240 /* listxattr */, 274 /* sysctlbyname */, 284 /* access_extended */, 327 /* issetugid */, 336 /* proc_info */,
	338 /* stat64 */, 339 /* fstat64 */, 340 /* lstat64 */, 344 /* getdirentries64 */, 345 /* statfs64 */, 346 /* fstatfs64 */,
	372 /* thread_selfid */, 396 /* read_nocancel */, 397 /* write_nocancel */, 398 /* open_nocancel */,
	399 /* close_nocancel */, 406 /* fcntl_nocancel */, 414 /* pread_nocancel */, 415 /* pwrite_nocancel */, 427 /* fsgetpath */,
	461 /* getattrlistbulk */, 463 /* openat */, 464 /* openat_nocancel */, 466 /* faccessat */, 469 /* fstatat */, 470 /* fstatat64 */,
	473 /* readlinkat */, 500 /* getentropy */,
};
static bool direct_on;

__attribute__((used)) static long direct_call(struct linux_mcontext* mc)
{
	const uint64_t nr = mc->x[16];
	if (!direct_on || nr >= 576 || !(direct_calls[nr >> 6] >> (nr & 63) & 1))
		return 1;
	serve_call(mc, NULL);
	return 0;
}

// A fault in Apple's code, said before Darling's own handling of it (APPLEHOST_VERBOSE): where, and how it got there
static struct linux_sigaction previous_fault[32];

// who makes a call: <root>/private/var/db/applehost-backtrace holds its number (a Mach trap's negative); the first
// few times a process with the full trace makes it, the return addresses up its stack are said
static long backtrace_call;
static int backtraces_left = -1;
static uint64_t dump_at;
static long watch_selector = -1;

static void backtrace_of_call(long nr, const struct linux_mcontext* mc)
{
	if (backtraces_left < 0)
	{
		backtraces_left = 0;
		char text[32] = "";
		int fd = open("/private/var/db/applehost-backtrace", O_RDONLY);
		if (fd >= 0)
		{
			long n = read(fd, text, sizeof(text) - 1);
			close(fd);
			text[n > 0 ? n : 0] = 0;
			backtrace_call = atol(text);
			backtraces_left = backtrace_call ? 6 : 0;
			// (a second number: that many of them instead of six)
			const char* more = strchr(text, ' ');
			if (backtrace_call && more && atol(more + 1) > 0)
				backtraces_left = (int) atol(more + 1);
			// "dump <seconds>": that long after the process started, every thread that is in a call, once
			if (strncmp(text, "dump ", 5) == 0)
				dump_at = mach_absolute_time() + (uint64_t) atol(text + 5) * 1000000000ull;
			// "selector <number>": the callers of every IOConnectCallMethod with that selector
			if (strncmp(text, "selector ", 9) == 0)
				watch_selector = atol(text + 9);
		}
	}
	if (dump_at && mach_absolute_time() > dump_at)
	{
		dump_at = 0;
		for (unsigned i = 0; i < THREADS; i++)
		{
			const struct linux_mcontext* other = threads[i].in_call;
			if (threads[i].tid <= 0 || !other || other == mc)
				continue;
			// (a thread that ended inside its last call left its entry behind, and its stack is gone)
			if (linux_syscall(linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), threads[i].tid, 0, 0, 0, 0, 131 /* tgkill */) != 0)
				continue;
			LOG("applehost: thread %ld is in call %d from 0x%llx (%llx, %llx, %llx), lr 0x%llx\n", threads[i].tid, (int) other->x[16], other->pc - 4,
				other->x[0], other->x[1], other->x[2], other->x[30] & 0x0000ffffffffffffull);
			uint64_t fp = other->x[29];
			for (int n = 0; n < 16 && fp > 0x1000 && !(fp & 7); n++)
			{
				const uint64_t* frame = (const uint64_t*) fp;
				LOG("applehost:   from 0x%llx\n", frame[1] & 0x0000ffffffffffffull);
				if (frame[0] <= fp)
					break;
				fp = frame[0];
			}
		}
	}
	bool selected = false;
	if (watch_selector >= 0 && nr == -47 && mc->x[0] && !(mc->x[1] & MACH64_MSG_VECTOR) && (uint32_t) (mc->x[4] >> 32) == 2865)
		selected = ((const uint32_t*) mc->x[0])[8] == (uint32_t) watch_selector;
	if (!selected && (!backtraces_left || nr != backtrace_call))
		return;
	if (!selected)
		backtraces_left--;
	LOG("applehost: call %ld from 0x%llx, lr 0x%llx\n", nr, mc->pc - 4, mc->x[30] & 0x0000ffffffffffffull);
	uint64_t fp = mc->x[29];
	for (int i = 0; i < 24 && fp > 0x1000 && !(fp & 7); i++)
	{
		const uint64_t* frame = (const uint64_t*) fp;
		LOG("applehost:   from 0x%llx\n", frame[1] & 0x0000ffffffffffffull);
		if (frame[0] <= fp)
			break;
		fp = frame[0];
	}
}

// Which file an address of code is mapped from, and where in it: Linux's own record (/proc/self/maps), for the
// libraries that are in no dyld cache (a program's own, Xcode's). "<path> + <file offset>" is what a disassembler
// of the file wants; nothing is said for the cache and for anonymous memory.
static void report_mapping(const char* what, uint64_t address)
{
	static char buffer[8192];
	long fd = linux_syscall(-100, (long) "/proc/self/maps", 0, 0, 0, 0, 56 /* openat */);
	if (fd < 0)
		return;
	size_t have = 0;
	for (;;)
	{
		long n = linux_syscall(fd, (long) buffer + have, sizeof(buffer) - 1 - have, 0, 0, 0, 63 /* read */);
		if (n <= 0)
			break;
		have += n;
		buffer[have] = 0;
		char* line = buffer;
		for (char* end; (end = strchr(line, '\n')); line = end + 1)
		{
			*end = 0;
			char* rest;
			uint64_t from = strtoull(line, &rest, 16);
			uint64_t to = *rest == '-' ? strtoull(rest + 1, &rest, 16) : 0;
			if (address < from || address >= to)
				continue;
			while (*rest == ' ')
				rest++;
			while (*rest && *rest != ' ')
				rest++; // (the permissions)
			uint64_t offset = strtoull(rest, &rest, 16);
			const char* path = strchr(rest, '/');
			if (path)
				LOG("applehost:   %s 0x%llx is %s + 0x%llx\n", what, address, path, address - from + offset);
			linux_syscall(fd, 0, 0, 0, 0, 0, LINUX_NR_close);
			return;
		}
		have = strlen(line);
		memmove(buffer, line, have);
	}
	linux_syscall(fd, 0, 0, 0, 0, 0, LINUX_NR_close);
}

static void report_fault(int sig, void* uc, bool apple)
{
	struct linux_mcontext* mc = MCONTEXT(uc);
	LOG("applehost[%d]: signal %d at pc 0x%llx (address 0x%llx), lr 0x%llx sp 0x%llx, %s code\n", trace_pid, sig, mc->pc, mc->fault_address,
		mc->x[30], mc->sp, apple ? "Apple's" : "Darling's");
	for (int i = 0; i < 30; i += 5)
		LOG("applehost:   x%d %llx %llx %llx %llx %llx\n", i, mc->x[i], mc->x[i + 1], mc->x[i + 2], mc->x[i + 3], mc->x[i + 4]);
	report_mapping("pc", mc->pc);
	uint64_t fp = mc->x[29];
	for (int i = 0; i < 24 && fp > 0x1000 && !(fp & 7); i++)
	{
		const uint64_t* frame = (const uint64_t*) fp;
		LOG("applehost:   from 0x%llx\n", frame[1] & 0x0000ffffffffffffull);
		if (i < 8)
			report_mapping("that", frame[1] & 0x0000ffffffffffffull);
		if (frame[0] <= fp)
			break;
		fp = frame[0];
	}
	// <root>/private/var/db/applehost-fault-words holds an address: the pointer there, the words it points to, and
	// the words each of those points to (read through /proc/self/mem: any of them may be no address at all)
	{
		char text[32] = "";
		int fd = open("/private/var/db/applehost-fault-words", O_RDONLY);
		long n = fd >= 0 ? read(fd, text, sizeof(text) - 1) : 0;
		if (fd >= 0)
			close(fd);
		text[n > 0 ? n : 0] = 0;
		uint64_t at = strtoull(text, NULL, 16), pointer = 0, words[8], more[8];
		if (text[0] == 'x')
		{
			// ("x21": the 48 words that a register of the fault points to)
			int n = atoi(text + 1);
			uint64_t from = n >= 0 && n < 31 ? mc->x[n] : 0, block[48];
			long self = linux_syscall(-100, (long) "/proc/self/mem", 0x80000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
			if (self >= 0 && linux_syscall(self, (long) block, sizeof(block), (long) from, 0, 0, 67 /* pread64 */) == sizeof(block))
				for (int i = 0; i < 48; i += 6)
					LOG("applehost:   x%d + 0x%x: %llx %llx %llx %llx %llx %llx\n", n, i * 8, block[i], block[i + 1], block[i + 2], block[i + 3], block[i + 4], block[i + 5]);
			else
				LOG("applehost:   x%d (0x%llx) points to nothing readable\n", n, from);
			if (self >= 0)
				linux_syscall(self, 0, 0, 0, 0, 0, 57 /* close */);
			at = 0;
		}
		long mem = at ? linux_syscall(-100, (long) "/proc/self/mem", 0x80000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */) : -1;
		if (mem >= 0 && linux_syscall(mem, (long) &pointer, 8, (long) at, 0, 0, 67 /* pread64 */) == 8)
		{
			LOG("applehost:   [0x%llx] = 0x%llx\n", at, pointer);
			long got = linux_syscall(mem, (long) words, sizeof(words), (long) pointer, 0, 0, 67);
			if (got != sizeof(words))
				LOG("applehost:     (not readable: %ld)\n", got);
			if (got == sizeof(words))
			{
				LOG("applehost:     -> %llx %llx %llx %llx %llx %llx %llx %llx\n", words[0], words[1], words[2], words[3], words[4], words[5], words[6], words[7]);
				for (int i = 0; i < 8; i++)
					if (words[i] > 0x10000 && linux_syscall(mem, (long) more, sizeof(more), (long) words[i], 0, 0, 67) == sizeof(more))
						LOG("applehost:     [%d] -> %llx %llx %llx %llx %llx %llx %llx %llx\n", i, more[0], more[1], more[2], more[3], more[4], more[5], more[6], more[7]);
			}
		}
		if (mem >= 0)
			linux_syscall(mem, 0, 0, 0, 0, 0, 57 /* close */);
	}
	// what the code was saying: the strings of the cache that its registers and stack point to
	for (int i = 0; i < 31 + 160; i++)
	{
		uint64_t v = i < 31 ? mc->x[i] : ((const uint64_t*) mc->sp)[i - 31];
		if (v < cache_base || v >= cache_base + cache_size)
			continue;
		const unsigned char* text = (const unsigned char*) v;
		int n = 0;
		while (n < 200 && (text[n] == '\n' || text[n] == '\t' || (text[n] >= 32 && text[n] < 127)))
			n++;
		if (n >= 8 && text[n] == 0)
			LOG("applehost:   \"%s\"\n", (const char*) text);
	}
}

static void fault(int sig, void* info, void* uc)
{
	uint64_t tp = get_tp();
	struct thread_entry* t = thread_entry(linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid), false);
	bool apple = t && tp != t->native_tp;
	if (apple)
		set_tp(t->native_tp);
	report_fault(sig, uc, apple);
	if (verbose && !apple)
	{
		extern void* sys_thread_get_tsd_base(void) __attribute__((weak));
		LOG("applehost:   this thread: Linux %ld, %s; kernel TSD 0x%llx, Apple TSD 0x%llx, workqueue self 0x%llx, TSD base now 0x%llx, offsets 0x%llx (Darling) 0x%llx (Apple)\n",
			linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid), t ? "known" : "not known", t ? (uint64_t) t->kernel_tsd : 0, t ? t->apple_tsd : 0,
			t ? t->wq_self : 0, sys_thread_get_tsd_base ? (uint64_t) sys_thread_get_tsd_base() : 0, darling_tsd_offset, apple_tsd_offset);
	}
	// Darling's handler next: the instruction faults again once this one is no longer in the way
	linux_syscall(sig, (long) &previous_fault[sig], 0, 8, 0, 0, LINUX_NR_rt_sigaction);
	if (apple)
		set_tp(tp);
}

static void report_faults(void)
{
	static const int signals[] = { 4, 7, 11, 5, 8 }; // Linux's SIGILL, SIGBUS, SIGSEGV, SIGTRAP, SIGFPE
	for (unsigned i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
	{
		// (on the thread's alternate stack, where it has one: a fault for want of stack is reported too)
		struct linux_sigaction sa = { .handler = fault, .flags = LINUX_SA_SIGINFO | 0x08000000 /* SA_ONSTACK */ };
		linux_syscall(signals[i], (long) &sa, (long) &previous_fault[signals[i]], 8, 0, 0, LINUX_NR_rt_sigaction);
	}
}

// The thread register around Darling's signal handlers and the program's own (patch-signals.py)

static void* signal_enter(int sig, void* info, void* uc)
{
	uint64_t tp = get_tp();
	struct thread_entry* t = thread_entry(linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid), false);
	// (an entry whose native_tp isn't set yet is one being made, by the emulation: its register is Linux's already)
	bool apple = t && t->native_tp && tp != t->native_tp;
	if (apple)
		set_tp(t->native_tp);
	if (changed_page_count && uc && (sig == 7 || sig == 11) && is_changed_page(MCONTEXT(uc)->fault_address))
		changed_page_touched(MCONTEXT(uc)->fault_address);
	// (tracing: a fault, said here too: the program's own handlers, set through the emulation, replaced fault())
	if (verbose && uc && (sig == 4 || sig == 5 || sig == 7 || sig == 8 || sig == 11))
		report_fault(sig, uc, apple);
	return apple ? (void*) tp : NULL; // NULL: it interrupted the emulation itself
}

// The registers a debugger is shown of a thread that a signal stopped (the emulation's state_to_kernel and back):
// when the signal came in while the emulation served a call of the program's (on the thread's own stack for it,
// or, without one, in the kernel side's code above 2^46), the program's at its trap, as XNU shows a thread in a
// call: lldb could unwind none of the emulation's frames. NULL: the interrupted registers are the program's own.
static void* user_state_hook(void* uc, void** call_uc)
{
	const struct linux_mcontext* mc = MCONTEXT(uc);
	struct thread_entry* t = thread_entry(linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid), false);
	if (!t || !t->in_call)
		return NULL;
	bool serving = t->host_stack ? (mc->sp <= t->host_stack && mc->sp > t->host_bottom) : mc->pc >= (1ull << 46);
	if (!serving)
		return NULL;
	*call_uc = t->call_uc;
	return (void*) t->in_call;
}

static void signal_exit(void* token)
{
	if (token)
		set_tp((uint64_t) token);
}

static void* app_handler_enter(void)
{
	uint64_t tp = get_tp();
	struct thread_entry* t = thread_entry(linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid), false);
	if (!t || tp != t->native_tp)
		return NULL;
	set_tp(t->apple_tsd);
	return (void*) tp;
}

static void app_handler_exit(void* token)
{
	if (token)
		set_tp((uint64_t) token);
}

static bool trap_system_calls(void)
{
	// SA_NODEFER: the handler runs with the thread's own mask (an exec from inside it must not leave SIGSYS blocked
	// in the new program, whose first system call would then kill it). And unblocked now, for a program started so.
	struct linux_sigaction sa = { .handler = sigsys, .flags = LINUX_SA_SIGINFO | LINUX_SA_NODEFER };
	unsigned long sigsys_bit = 1ul << (LINUX_SIGSYS - 1);
	linux_syscall(1 /* SIG_UNBLOCK */, (long) &sigsys_bit, 0, 8, 0, 0, LINUX_NR_rt_sigprocmask);
	long r = linux_syscall(LINUX_SIGSYS, (long) &sa, 0, 8, 0, 0, LINUX_NR_rt_sigaction);
	if (r != 0)
	{
		LOG("applehost: cannot handle SIGSYS: %ld\n", r);
		return false;
	}
	// by the upper half of the caller's address: the kernel side's code may call Linux, everything else is Apple's
	static struct sock_filter filter[] = {
		{ 0x20, 0, 0, 12 },                              // A = instruction_pointer >> 32
		{ 0x35, 2, 0, (uint32_t) (KERNEL_SIDE >> 32) },  // A >= 2^46 >> 32 ? allow
		{ 0x15, 1, 0, DARLING_DYLD_GB4 },                // A == Darling's dyld ? allow
		{ 0x06, 0, 0, SECCOMP_RET_TRAP },
		{ 0x06, 0, 0, SECCOMP_RET_ALLOW },
	};
	struct sock_fprog prog = { .len = sizeof(filter) / sizeof(filter[0]), .filter = filter };
	// one filter serves a process and all it execs (filters are inherited and never leave): only a process without
	// applehost's installs it. Another filter there (a container's) is not applehost's: Docker's default profile
	// answers Apple's calls ENOSYS, and only applehost's own traps them.
	if (linux_syscall(21 /* PR_GET_SECCOMP */, 0, 0, 0, 0, 0, LINUX_NR_prctl) == LINUX_SECCOMP_MODE_FILTER && own_filter_present())
		return true;
	r = linux_syscall(LINUX_PR_SET_SECCOMP, LINUX_SECCOMP_MODE_FILTER, (long) &prog, 0, 0, 0, LINUX_NR_prctl);
	if (r != 0)
	{
		// not root in its user namespace: a filter then needs no_new_privs
		linux_syscall(LINUX_PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0, 0, LINUX_NR_prctl);
		r = linux_syscall(LINUX_PR_SET_SECCOMP, LINUX_SECCOMP_MODE_FILTER, (long) &prog, 0, 0, 0, LINUX_NR_prctl);
	}
	if (r != 0)
	{
		LOG("applehost: cannot install the system call filter: %ld\n", r);
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Code outside the cache: the same rewrites dscbake makes

static void patch_words(uint32_t* words, uint64_t count)
{
	for (uint64_t i = 0; i < count; i++)
	{
		uint32_t w = words[i];
		if ((w & ~0x1fu) == 0xd53bd060) // mrs xN, tpidrro_el0 -> mrs xN, tpidr_el0
			words[i] = 0xd53bd040 | (w & 0x1f);
		else if ((w & ~0x1fu) == 0xd53bd040) // mrs xN, tpidr_el0 (the CPU number) -> mov xN, #0
			words[i] = 0xd2800000 | (w & 0x1f);
	}
}

// the sections of instructions of a mapped image; writable_text: its __TEXT is still writable (else made so, and back)
static void patch_image(const struct mach_header_64* mh, uint64_t slide, bool writable_text)
{
	const struct load_command* lc = (const struct load_command*) (mh + 1);
	for (uint32_t i = 0; i < mh->ncmds; i++, lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
	{
		if (lc->cmd != LC_SEGMENT_64)
			continue;
		const struct segment_command_64* seg = (const struct segment_command_64*) lc;
		const struct section_64* sect = (const struct section_64*) (seg + 1);
		for (uint32_t j = 0; j < seg->nsects; j++, sect++)
		{
			if (!(sect->flags & (S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS)) || sect->size == 0)
				continue;
			uint64_t start = sect->addr + slide;
			uint64_t page = start & ~0x3fffULL, end = (start + sect->size + 0x3fff) & ~0x3fffULL;
			if (!writable_text && mprotect((void*) page, end - page, PROT_READ | PROT_WRITE) != 0)
			{
				LOG("applehost: cannot make %.16s writable\n", sect->sectname);
				continue;
			}
			patch_words((uint32_t*) start, sect->size / 4);
			if (!writable_text)
				mprotect((void*) page, end - page, PROT_READ | PROT_EXEC);
		}
	}
}

// (only the segment of instructions, for an image dyld has just mapped: its other segments are not there yet)
static void patch_image_text(const struct mach_header_64* mh, uint64_t slide)
{
	const struct load_command* lc = (const struct load_command*) (mh + 1);
	for (uint32_t i = 0; i < mh->ncmds; i++, lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
	{
		const struct segment_command_64* seg = (const struct segment_command_64*) lc;
		if (lc->cmd != LC_SEGMENT_64 || strcmp(seg->segname, "__TEXT") != 0)
			continue;
		const struct section_64* sect = (const struct section_64*) (seg + 1);
		for (uint32_t j = 0; j < seg->nsects; j++, sect++)
		{
			if (!(sect->flags & (S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS)) || sect->size == 0)
				continue;
			uint64_t start = sect->addr + slide;
			// (the host's pages, 4K: the image's segments end on those, and the next one is not mapped yet)
			uint64_t page = start & ~(HOST_PAGE - 1), end = (start + sect->size + HOST_PAGE - 1) & ~(HOST_PAGE - 1);
			if (mprotect((void*) page, end - page, PROT_READ | PROT_WRITE) != 0)
			{
				LOG("applehost: cannot make %.16s writable\n", sect->sectname);
				continue;
			}
			patch_words((uint32_t*) start, sect->size / 4);
			mprotect((void*) page, end - page, PROT_READ | PROT_EXEC);
		}
		break;
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Audit sessions. XNU keeps each process's (struct auditinfo_addr: the audit user, a mask, the terminal, the
// session's ID at +36, flags at +40); a child has its parent's, and a process makes a new one with setaudit_addr
// and AU_ASSIGN_ASID (loginwindow, for the session at its screen). LaunchServices keeps its sessions by that ID and
// stops when two are the same; with no session at all (ID 0) it stops the program that asks. The emulation keeps
// none. darlingserver keeps the session's ID and the audit user in the task's audit token (audit_tell), which a
// fork's child has from its parent and a new program keeps: that is where a program finds its session when it
// starts. The rest is in a file per session ("s" and its ID) in /private/var/db/applehost-audit (emptied by process 1
// when it starts). A task with no session in its token is in the first one (100000, launchd's and what it starts).
// (There was a file per process too, and a program took its own or its parent's. A fork's child that asked nothing
// had none: every program a shell started from a subshell, as in `$(tool | cut -c1-9)`, was in the first session, not
// the desktop's, and got no list of windows, no session dictionary: tools/calls/session-inheritance.c.)
#define AUDIT_DIR "/private/var/db/applehost-audit"
static bool audit_known;

static bool audit_read(const char* name, uint8_t* info)
{
	char path[96];
	snprintf(path, sizeof(path), AUDIT_DIR "/%s", name);
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	bool whole = read(fd, info, 48) == 48;
	close(fd);
	return whole;
}

static void audit_write(const char* name, const uint8_t* info)
{
	char path[96];
	snprintf(path, sizeof(path), AUDIT_DIR "/%s", name);
	int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	if (fd < 0)
	{
		mkdir(AUDIT_DIR, 0755);
		fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	}
	if (fd < 0)
		return;
	write(fd, info, 48);
	close(fd);
}

// The session's ID into the task's audit token, which darlingserver keeps and stamps on what the task sends
// (task_set_info with a flavor of this project's: install.sh). Servers know their callers' sessions by it.
static void audit_tell(void)
{
	if (!kernel)
		return;
	long none[9] = { 0 };
	uint32_t task = (uint32_t) mach(MACH_TRAP_task_self, none);
	uint32_t reply_port = (uint32_t) mach(26 /* mach_reply_port */, none);
	// (the session, then the audit user: RunningBoard picks the launchd domain an application starts in by the
	// asking process's audit user, and loginwindow's, which is none, is what names the login window's domain)
	uint32_t message[24] = { 0x1513, 48, task, reply_port, 0, 3406 /* task_set_info */, 0, 1, 0x41554454, 2 };
	memcpy(&message[10], audit_mine + 36, 4);
	memcpy(&message[11], audit_mine, 4);
	long send[9] = { (long) message, 3, 48, sizeof(message), reply_port, 0, 0, 0, 0 };
	long r = mach_msg_whole(send);
	if (verbose && (r != 0 || message[8] != 0))
		LOG("applehost[%d]: the audit session was not taken: 0x%lx, 0x%x\n", trace_pid, r, message[8]);
	long drop[9] = { task, reply_port, 1 /* the receive right */, -1 };
	mach(19 /* mach_port_mod_refs */, drop);
}

// The session's record, for auditon and for those that join it
static void audit_store(void)
{
	char name[32];
	int32_t session;
	memcpy(&session, audit_mine + 36, 4);
	snprintf(name, sizeof(name), "s%d", session);
	audit_write(name, audit_mine);
}

// The session's ID and the audit user that this task's audit token says (audit_tell put them there, in this process
// or in one it comes from); false when there are none.
static bool audit_told(int32_t* session, int32_t* user)
{
	if (!kernel)
		return false;
	long none[9] = { 0 };
	uint32_t task = (uint32_t) mach(MACH_TRAP_task_self, none);
	uint32_t reply_port = (uint32_t) mach(26 /* mach_reply_port */, none);
	uint32_t message[32] = { 0x1513, 40, task, reply_port, 0, 3405 /* task_info */, 0, 1, 15 /* TASK_AUDIT_TOKEN */, 8 };
	long send[9] = { (long) message, 3, 40, sizeof(message), reply_port, 0, 0, 0, 0 };
	long r = mach_msg_whole(send);
	// (the reply: the result at word 8, the count at 9, then the token's eight words)
	bool told = r == 0 && message[5] == 3505 && message[8] == 0 && message[9] == 8 && message[16] >= 100000;
	if (told)
	{
		memcpy(session, &message[16], 4);
		memcpy(user, &message[10], 4);
	}
	long drop[9] = { task, reply_port, 1 /* the receive right */, -1 };
	mach(19 /* mach_port_mod_refs */, drop);
	return told;
}

static void audit_resolve(void)
{
	if (audit_known)
		return; // (a fork's child too: what its parent had is in its memory, and in its token)
	int32_t session = 100000, user = -1; // (no audit user)
	bool told = audit_told(&session, &user);
	char name[32];
	snprintf(name, sizeof(name), "s%d", session);
	if (!told || !audit_read(name, audit_mine))
		memset(audit_mine, 0, sizeof(audit_mine));
	memcpy(audit_mine, &user, 4);
	memcpy(audit_mine + 36, &session, 4);
	audit_known = true;
	if (!told)
		audit_tell();
}

// A session's port: XNU has one port for a session, which launchd asks for by the session's ID
// (audit_session_port), hands to posix_spawn for a child that is to start in the session, and which a process joins
// a session by (audit_session_join). Here a port of the asking process's own stands for the session, in that
// process only: enough for those three, each of which happens within one process.
static struct { uint32_t port; int32_t session; } audit_ports[64];

static uint32_t audit_port(int32_t session)
{
	for (unsigned i = 0; i < sizeof(audit_ports) / sizeof(audit_ports[0]); i++)
		if (audit_ports[i].port && audit_ports[i].session == session)
		{
			// (each asking gets a send right of its own, as from the kernel)
			long more[9] = { task_self_name, audit_ports[i].port, 0 /* MACH_PORT_RIGHT_SEND */, 1 };
			mach(19 /* mach_port_mod_refs */, more);
			return audit_ports[i].port;
		}
	long none[9] = { 0 };
	uint32_t task = task_self_name ? task_self_name : (uint32_t) mach(MACH_TRAP_task_self, none);
	uint32_t name = 0;
	long allocate[9] = { task, 1 /* MACH_PORT_RIGHT_RECEIVE */, (long) &name };
	if (mach(16 /* mach_port_allocate */, allocate) != 0 || !name)
		return 0;
	long insert[9] = { task, name, name, 20 /* MACH_MSG_TYPE_MAKE_SEND */ };
	mach(21 /* mach_port_insert_right */, insert);
	for (unsigned i = 0; i < sizeof(audit_ports) / sizeof(audit_ports[0]); i++)
		if (!audit_ports[i].port)
		{
			audit_ports[i].port = name;
			audit_ports[i].session = session;
			break;
		}
	return name;
}

static int32_t audit_session_of(uint32_t port)
{
	for (unsigned i = 0; port && i < sizeof(audit_ports) / sizeof(audit_ports[0]); i++)
		if (audit_ports[i].port == port)
			return audit_ports[i].session;
	return 0;
}

// This process is in a session from now on (what the session's first process set, if it is on record)
static void audit_enter(int32_t session)
{
	char name[32];
	snprintf(name, sizeof(name), "s%d", session);
	if (!audit_read(name, audit_mine))
	{
		memset(audit_mine, 0, sizeof(audit_mine));
		memset(audit_mine, 0xff, 4);
	}
	memcpy(audit_mine + 36, &session, 4);
	audit_known = true;
	audit_tell();
}

#define AUDIT_VARIABLE "APPLEHOST_AUDIT_SESSION="
static int32_t audit_inherited; // (from the environment, when this program was started into a session)

static long audit_spawn(long nr, long* args)
{
	// the description's port actions: a count at +4, then 24 bytes each, of which one word is the port
	const uint64_t* description = (const uint64_t*) args[2];
	int32_t session = 0;
	if (description && description[4] >= 8 && description[5])
	{
		const int32_t* actions = (const int32_t*) description[5];
		int count = actions[1];
		for (int i = 0; i < count && i < 16 && !session; i++)
			for (int k = 0; k < 6 && !session; k++)
				session = audit_session_of((uint32_t) actions[2 + 6 * i + k]);
	}
	const char* const* environment = (const char* const*) args[4];
	if (verbose && !trace_terse)
	{
		const char* const* arguments = (const char* const*) args[3];
		LOG("applehost[%d]: posix_spawn \"%s\" (\"%s\"), flags 0x%x, %d bytes of port actions, session %d\n", trace_pid,
			(const char*) args[1], arguments && arguments[0] && arguments[1] ? arguments[1] : "",
			description && description[0] >= 2 && description[1] ? *(const uint16_t*) description[1] : 0,
			description ? (int) description[4] : 0, session);
		// the description's (size, pointer) pairs: attributes, file actions, port actions, then the newer ones
		for (int i = 0; description && i < 12; i++)
			if (description[2 * i] || description[2 * i + 1])
				LOG("applehost[%d]:   description %d: %llu bytes at 0x%llx\n", trace_pid, i,
					(unsigned long long) description[2 * i], (unsigned long long) description[2 * i + 1]);
		if (description && description[0] && description[1])
		{
			const uint32_t* words = (const uint32_t*) description[1];
			for (uint64_t i = 0; i + 8 <= description[0] / 4 && i < 96; i += 8)
				LOG("applehost[%d]:   attributes +%llu: %x %x %x %x %x %x %x %x\n", trace_pid, (unsigned long long) i * 4,
					words[i], words[i + 1], words[i + 2], words[i + 3], words[i + 4], words[i + 5], words[i + 6], words[i + 7]);
		}
		if (description && description[2] >= 8 && description[3])
		{
			// file actions: allocated and used counts, then 1040 bytes each (type, descriptor, then a path or more)
			const int32_t* actions = (const int32_t*) description[3];
			LOG("applehost[%d]:   %d file actions in %llu bytes\n", trace_pid, actions[1], (unsigned long long) description[2]);
			for (int i = 0; i < actions[1] && i < 16; i++)
			{
				const int32_t* action = (const int32_t*) ((const char*) actions + 8 + (size_t) i * 1040);
				LOG("applehost[%d]:   file action: type %d descriptor %d: %x %x %x \"%.80s\"\n", trace_pid, action[0], action[1],
					action[2], action[3], action[4], (const char*) (action + 4));
			}
		}
	}
	if (!session || !environment)
		return bsd(nr, args);
	const char* with[1024];
	char variable[48];
	int n = 0;
	for (; environment[n] && n < 1022; n++)
		with[n] = environment[n];
	if (environment[n])
		return bsd(nr, args);
	snprintf(variable, sizeof(variable), AUDIT_VARIABLE "%d", session);
	with[n] = variable;
	with[n + 1] = NULL;
	long changed[9] = { args[0], args[1], args[2], args[3], (long) with, args[5], args[6], args[7], args[8] };
	return bsd(nr, changed);
}

// (when a program starts: process 1 empties the directory; every other finds its session)
static void audit_start(void)
{
	if (getpid() != 1)
	{
		if (audit_inherited)
			audit_enter(audit_inherited);
		else
			audit_resolve();
		return;
	}
	DIR* directory = opendir(AUDIT_DIR);
	if (!directory)
		return;
	for (struct dirent* entry; (entry = readdir(directory)); )
	{
		if (entry->d_name[0] == '.')
			continue;
		char path[96 + sizeof(entry->d_name)];
		snprintf(path, sizeof(path), AUDIT_DIR "/%s", entry->d_name);
		unlink(path);
	}
	closedir(directory);
}

// ---------------------------------------------------------------------------------------------------------------------
// Code signatures: what a program is entitled to

// The file that a process runs, open for reading: the one it was started from, which the server holds from then on. What a
// program is (its signature, its entitlements, its UUID) is read from that, as a Mac's kernel has it from the program's start.
// said: what the server was told of it then. The file can be written to later, by the program too: see program_blob.
static int program_open(int pid, struct program_said* said)
{
	int fd = -1;
	memset(said, 0, sizeof(*said));
	int error = kernel->program_file(pid, &fd, &said->words[0], &said->words[1], &said->words[2], &said->words[3], &said->status, &said->written);
	said->said = error == 0 && fd >= 0;
	if (said->said)
		return fd;
	memset(said, 0, sizeof(*said));
	said->unknown = error != 3; // ESRCH: none was said. (A program that runs here can't bring that about: it is said before it starts.)
	if (said->unknown)
		return -1;
	// (one of Darling's own, which says none, and has no entitlements)
	char path[1024];
	return program_of(pid, path, sizeof(path)) ? open(path, O_RDONLY | O_CLOEXEC) : -1;
}

// Where that file is, as proc_pidpath says it: false when it is nowhere any more
static bool program_of(int pid, char* path, size_t room)
{
	char whole[1024] = "";
	long a[9] = { 2 /* PROC_INFO_CALL_PIDINFO */, pid, 11 /* PROC_PIDPATHINFO */, 0, (long) whole, sizeof(whole) };
	if (bsd(336 /* proc_info */, a) < 0) // (0 when it is found)
		return false;
	whole[sizeof(whole) - 1] = 0;
	strncpy(path, whole, room - 1);
	path[room - 1] = 0;
	return path[0] == '/';
}

static uint32_t big32(const uint8_t* p)
{
	return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

// The same of a signature that begins at this place of a file.
static long signature_blob_at(int fd, uint64_t offset, uint32_t magic, uint8_t* out, size_t room)
{
	uint8_t super[12 + 8 * 32];
	if (pread(fd, super, sizeof(super), offset) < 12 || big32(super) != 0xfade0cc0)
		return 0;
	uint64_t at = 0;
	long found = big32(super + 4);
	if (magic != 0xfade0cc0) // (that one is the whole of it)
	{
		uint32_t blobs = big32(super + 8);
		found = 0;
		for (uint32_t k = 0; k < blobs && k < 32 && !found; k++)
		{
			uint8_t header[8];
			at = big32(super + 12 + 8 * k + 4);
			if (pread(fd, header, 8, offset + at) == 8 && big32(header) == magic)
				found = big32(header + 4);
		}
	}
	size_t part = (size_t) found < room ? (size_t) found : room;
	return pread(fd, out, part, offset + at) == (ssize_t) part ? found : 0;
}

// Where in a program's file the code signature of the part that runs is, and how long; false when there is none.
#define COMMANDS_ROOM 0x8000
static bool signature_place(int fd, uint64_t* offset, uint64_t* length)
{
	uint8_t* commands = fd >= 0 ? scratch(COMMANDS_ROOM) : NULL;
	if (!commands)
		return false;
	bool found = false;
	uint64_t base = slice_offset(fd); // (the part that runs)
	struct mach_header_64 mh;
	if (pread(fd, &mh, sizeof(mh), base) == sizeof(mh) && mh.magic == MH_MAGIC_64 && mh.sizeofcmds <= COMMANDS_ROOM
		&& pread(fd, commands, mh.sizeofcmds, base + sizeof(mh)) == (ssize_t) mh.sizeofcmds)
	{
		const struct load_command* lc = (const struct load_command*) commands;
		for (uint32_t i = 0; i < mh.ncmds && (const uint8_t*) lc + 16 <= commands + mh.sizeofcmds && !found; i++,
			lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
			if (lc->cmd == 0x1d /* LC_CODE_SIGNATURE */ && lc->cmdsize >= 16)
			{
				*offset = base + ((const uint32_t*) lc)[2];
				*length = ((const uint32_t*) lc)[3];
				found = true;
			}
	}
	scratch_done(commands, COMMANDS_ROOM);
	return found;
}

// One blob of the code signature of a program's file, by its magic number: its length, with the blob in `out`, or as much of its
// start as fits; 0 when there is none.
static long signature_blob(int fd, uint32_t magic, uint8_t* out, size_t room)
{
	uint64_t offset, length;
	return signature_place(fd, &offset, &length) ? signature_blob_at(fd, offset, magic, out, room) : 0;
}

// A blob of a whole signature, if that is the one of a running program as it started: its code directory has the hash that the
// server was told then, and the two forms of the entitlements the hashes that this directory gives for them. -1: it isn't.
static long blob_as_started(const uint8_t* whole, long length, const struct program_said* said, uint32_t magic, uint8_t* out, size_t room)
{
	long found = -1;
	const uint8_t* directory = NULL;
	const uint8_t* wanted = magic == 0xfade0cc0u ? whole : NULL;
	uint32_t directory_length = 0;
	for (uint32_t k = 0; length >= 12 && k < big32(whole + 8) && k < 32 && 12 + 8 * ((long) k + 1) <= length; k++)
	{
		uint64_t at = big32(whole + 12 + 8 * k + 4);
		if (at + 8 > (uint64_t) length || big32(whole + at + 4) < 8 || at + big32(whole + at + 4) > (uint64_t) length)
			continue;
		if (!directory && big32(whole + at) == 0xfade0c02u)
			directory = whole + at, directory_length = big32(whole + at + 4);
		if (!wanted && big32(whole + at) == magic)
			wanted = whole + at;
	}
	uint8_t hash[32] = { 0 };
	if (directory && directory_length >= 44)
		signed_hash(directory[37], directory, directory_length, hash);
	else
		wanted = NULL;
	if (memcmp(hash, said->hash, sizeof(hash)) != 0)
		return -1;
	found = wanted ? (long) big32(wanted + 4) : 0;
	if (wanted && (magic == 0xfade7171u || magic == 0xfade7172u))
	{
		uint32_t slot = magic == 0xfade7171u ? 5 : 7, hashes = big32(directory + 16), each = directory[36];
		if (each < 20 || each > 32 || big32(directory + 24) < slot || hashes < 44 + slot * each || hashes > directory_length)
			return -1;
		signed_hash(directory[37], wanted, (uint32_t) found, hash);
		if (memcmp(hash, directory + hashes - slot * each, each) != 0)
			return -1;
	}
	if (found > 0)
		memcpy(out, wanted, (size_t) found < room ? (size_t) found : room);
	return found;
}

// The same of a running program's file, but only as its signature was when the program started. The file can have other contents
// since; then it is the copy that the server made before they were written. Each of the two counts only with the hash that the
// server was told at the start, and what is given is what was checked: it is all of one reading.
// -1: nothing can be said; or, for the program itself, its file was opened for writing. On a Mac that is enough: such a program has
// no entitlements and no identifier, while its hash, its status and the whole signature stay. (Who answers for another keeps them
// all: there `written` is not set.)
static long program_blob(int fd, const struct program_said* said, uint32_t magic, uint8_t* out, size_t room)
{
	if (said->unknown)
		return -1;
	if (!said->said) // (one of Darling's own programs)
		return fd >= 0 && (magic == 0xfade7171u || magic == 0xfade7172u) ? -1 : signature_blob(fd, magic, out, room);
	if (said->written && magic != 0xfade0cc0u)
		return -1;
	const long most = 0x1100000; // (a directory for a program of 2 GB, and what else is in a signature)
	uint8_t* whole = scratch(most);
	if (!whole)
		return -1;
	long length = signature_blob(fd, 0xfade0cc0u, whole, most);
	long found = length > most ? -1 : blob_as_started(whole, length, said, magic, out, room);
	int kept = -1;
	if (found < 0 && kernel->program_signature(fd, said->words[0], said->words[1], said->words[2], said->words[3], &kept) == 0 && kept >= 0)
	{
		length = signature_blob_at(kept, 0, 0xfade0cc0u, whole, most);
		found = length > most ? -1 : blob_as_started(whole, length, said, magic, out, room);
		close(kept);
	}
	scratch_done(whole, most);
	return found;
}

// The entitlements that the signature of a program's file grants it: the property list as a string, empty when there are none.
static char* program_list(int fd, const struct program_said* said)
{
	char* list = scratch(ENTITLEMENTS_ROOM);
	long length = list ? program_blob(fd, said, 0xfade7171u, (uint8_t*) list, ENTITLEMENTS_ROOM - 1) : 0;
	if (list && length > 8 && length < ENTITLEMENTS_ROOM)
	{
		memmove(list, list + 8, length - 8); // (after the blob's own header)
		list[length - 8] = 0;
	}
	else if (list)
		list[0] = 0;
	return list;
}

// The same as the kernel packs a property list (XNU's OSSerializeBinary), made from the form that a signature has them in as DER:
// its length, 0 when there are none or it isn't such a form. Every thing is a word, its kind in the high byte and its size or
// count in the others, the highest bit set for the last one of what holds it, and then what it holds, in whole words.
struct packing { uint8_t* out; size_t room, used; bool bad; };
static void pack(struct packing* to, uint32_t word, const void* what, size_t length)
{
	size_t whole = 4 + ((length + 3) & ~(size_t) 3);
	if (to->bad || length > ENTITLEMENTS_ROOM || to->used + whole > to->room)
	{
		to->bad = true;
		return;
	}
	memset(to->out + to->used, 0, whole);
	memcpy(to->out + to->used, &word, 4);
	memcpy(to->out + to->used + 4, what, length);
	to->used += whole;
}

// One thing of DER at *at, before the end: its tag, with where it starts and its length, and *at after it; 0 when it isn't whole.
static uint8_t der_next(const uint8_t** at, const uint8_t* end, const uint8_t** start, size_t* length)
{
	const uint8_t* p = *at;
	if (end - p < 2)
		return 0;
	uint8_t tag = *p++;
	size_t size = *p++;
	if (size & 0x80)
	{
		unsigned bytes = size & 0x7f;
		if (bytes < 1 || bytes > 3 || end - p < (long) bytes)
			return 0;
		for (size = 0; bytes; bytes--)
			size = size << 8 | *p++;
	}
	if (size > (size_t) (end - p))
		return 0;
	*start = p;
	*length = size;
	*at = p + size;
	return tag;
}

static void pack_der(struct packing* to, uint8_t tag, const uint8_t* start, size_t length, uint32_t last, int depth)
{
	const uint8_t* end = start + length;
	const uint8_t* at = start;
	const uint8_t* thing;
	size_t size;
	if (tag == 0x01 && length == 1)
		pack(to, last | 0x0b000000 | (start[0] != 0), "", 0);
	else if (tag == 0x02 && length >= 1 && length <= 8)
	{
		int64_t number = (int8_t) start[0];
		for (size_t i = 1; i < length; i++)
			number = (int64_t) ((uint64_t) number << 8 | start[i]);
		pack(to, last | 0x04000000 | 64, &number, 8);
	}
	else if (tag == 0x0c)
		pack(to, last | 0x09000000 | (uint32_t) length, start, length);
	else if (tag == 0x04)
		pack(to, last | 0x0a000000 | (uint32_t) length, start, length);
	else if ((tag == 0x30 || tag == 0xb0) && depth < 16)
	{
		uint32_t count = 0;
		while (at < end && der_next(&at, end, &thing, &size))
			count++;
		if (at != end)
			to->bad = true;
		pack(to, last | (tag == 0x30 ? 0x02000000 : 0x01000000) | count, "", 0);
		at = start;
		for (uint32_t i = 1; i <= count && !to->bad; i++)
		{
			uint8_t kind = der_next(&at, end, &thing, &size);
			if (tag == 0xb0)
			{
				// (a pair: the key, and what it has)
				const uint8_t* pair = thing;
				const uint8_t* pair_end = thing + size;
				char key[256] = "";
				if (kind != 0x30 || der_next(&pair, pair_end, &thing, &size) != 0x0c || size >= sizeof(key))
				{
					to->bad = true;
					break;
				}
				memcpy(key, thing, size);
				pack(to, 0x08000000 | (uint32_t) (size + 1), key, size + 1);
				kind = der_next(&pair, pair_end, &thing, &size);
			}
			pack_der(to, kind, thing, size, i == count ? 0x80000000u : 0, depth + 1);
		}
	}
	else
		to->bad = true;
}

static long packed_list(const uint8_t* der, size_t length, uint8_t* out, size_t room)
{
	const uint8_t* at = der;
	const uint8_t* start;
	size_t size;
	struct packing to = { out, room, 0, false };
	if (der_next(&at, der + length, &start, &size) != 0x70) // (an application's 16: a version and the list)
		return 0;
	const uint8_t* end = start + size;
	at = start;
	if (der_next(&at, end, &start, &size) != 0x02 || der_next(&at, end, &start, &size) != 0xb0)
		return 0;
	pack(&to, 0xd3, "", 0);
	pack_der(&to, 0xb0, start, size, 0x80000000u, 0);
	return to.bad ? 0 : (long) to.used;
}

// Whether one of them is there (the key, and <true/> after it).
static bool list_grants(const char* list, const char* name)
{
	char key[256];
	snprintf(key, sizeof(key), "<key>%s</key>", name);
	const char* at = list ? strstr(list, key) : NULL;
	if (!at)
		return false;
	at += strlen(key);
	while (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r')
		at++;
	return strncmp(at, "<true/>", 7) == 0;
}

// Whether this program's does.
static bool entitled(const char* name)
{
	struct program_said said;
	int fd = program_open(getpid(), &said);
	char* list = program_list(fd, &said);
	bool found = list_grants(list, name);
	scratch_done(list, ENTITLEMENTS_ROOM);
	if (fd >= 0)
		close(fd);
	return found;
}

// A running program's status (csops, operation 0): what the signature of the file it was started from says, as on macOS 27.0.1
// (tools/calls/code-status.mac.txt). before: the emulation's answer, which stands for the system's programs and the simulator's.
static uint32_t file_status(int fd, const char* path, uint32_t before, const struct program_said* said)
{
	enum { VALID = 1, GET_TASK_ALLOW = 4, FORCED_LV = 0x10, HARD = 0x100, KILL = 0x200, ENFORCEMENT = 0x1000, REQUIRE_LV = 0x2000, ENTITLEMENTS = 0x4000,
		RUNTIME = 0x10000, PLATFORM_DYLD = 0x2000000, PLATFORM = 0x4000000, SIGNED = 0x20000000 };
	if (is_system_file(path) || strstr(path, "/RuntimeRoot/"))
		return before | VALID | PLATFORM | SIGNED;
	struct signature is = { 0 };
	signature_of(fd, &is);
	// (the signature's own flags that a running program keeps: hard, restrict, enforcement, library validation, the hardened runtime, the linker's)
	uint32_t status = VALID | KILL | PLATFORM_DYLD | SIGNED | (is.flags & 0x33900);
	if (is.apples_tool)
		return status | PLATFORM | ENTITLEMENTS;
	char* list = program_list(fd, said);
	if (is.flags & RUNTIME)
	{
		bool writes_code = list_grants(list, "com.apple.security.cs.allow-unsigned-executable-memory");
		bool unprotected = list_grants(list, "com.apple.security.cs.disable-executable-page-protection");
		status |= (unprotected ? 0 : HARD) | (unprotected || writes_code ? 0 : ENFORCEMENT);
		if (!(is.flags & REQUIRE_LV) && !list_grants(list, "com.apple.security.cs.disable-library-validation"))
			status |= FORCED_LV;
	}
	if (list_grants(list, "com.apple.security.get-task-allow") || list_grants(list, "get-task-allow"))
		status |= GET_TASK_ALLOW;
	scratch_done(list, ENTITLEMENTS_ROOM);
	return status;
}
// This program's file as it is now: its code directory's hash, its status (0: one of the system's or the simulator's), its times
static void own_as_it_is(struct program_said* is, struct file_key* key)
{
	char path[1024];
	file_key(own_file, key);
	if (!code_directory_hash(own_file, is->hash))
		memset(is->hash, 0, sizeof(is->hash));
	bool whose = file_path(own_file, path);
	is->status = whose && (is_system_file(path) || strstr(path, "/RuntimeRoot/")) ? 0 : file_status(own_file, whose ? path : "", 0, is);
}
static uint32_t code_status(int pid, uint32_t before)
{
	char path[1024];
	struct program_said said;
	int fd = program_open(pid, &said);
	if (said.unknown)
		return 0;
	if (fd < 0) // (a program of the kernel's, or one that has just ended)
		return before | 0x24000001 /* valid, the system's, signed */;
	if (!said.status && !program_of(pid, path, sizeof(path)))
		path[0] = 0;
	// (as it was when the program started, whatever its file holds now)
	uint32_t status = said.status ? said.status : file_status(fd, path, before, &said);
	close(fd);
	return status;
}

// The descriptor a path names (/dev/fd/<number>, /dev/stdin, /dev/stdout, /dev/stderr), or -1.
static long named_descriptor(const char* path)
{
	static const char* const standard[] = { "/dev/stdin", "/dev/stdout", "/dev/stderr" };
	if (!path || strncmp(path, "/dev/", 5) != 0)
		return -1;
	for (long i = 0; i < 3; i++)
		if (strcmp(path, standard[i]) == 0)
			return i;
	if (strncmp(path, "/dev/fd/", 8) != 0 || !path[8])
		return -1;
	long number = 0;
	for (const char* c = path + 8; *c; c++)
	{
		if (*c < '0' || *c > '9' || number > 1000000)
			return -1;
		number = number * 10 + (*c - '0');
	}
	return number;
}

// Whether a path is under one of these folders, or is it.
static bool is_under(const char* path, const char* const* folders, unsigned count)
{
	for (unsigned i = 0; i < count; i++)
	{
		size_t length = strlen(folders[i]);
		if (strncmp(path, folders[i], length) == 0 && (path[length] == 0 || path[length] == '/'))
			return true;
	}
	return false;
}

// Whether a file is on a Mac's system volume, by its whole path, links followed. Only what a Mac has there is named, and
// every other path isn't on it (a folder of our own at the root, a mount, one nobody thought of): the wrong answer that
// way has a bundle's files checked, the other way has them passed unread. Not on it: the Data volume's folders in /System
// and /usr (/usr/share/firmlinks), and /System/Volumes, where the other volumes are.
static bool path_on_system_volume(const char* path)
{
	static const char* const system[] = { "/System", "/usr", "/bin", "/sbin" };
	static const char* const others[] = {
		"/usr/local", "/usr/libexec/cups", "/usr/share/snmp", "/System/Volumes", "/System/Library/Caches", "/System/Library/Assets",
		"/System/Library/AssetsV2", "/System/Library/PreinstalledAssets", "/System/Library/PreinstalledAssetsV2", "/System/Library/Speech",
		"/System/Library/CoreServices/CoreTypes.bundle/Contents/Library",
	};
	return strcmp(path, "/") == 0 // (fseventsd looks for the volume with MNT_ROOTFS)
		|| (is_under(path, system, sizeof(system) / sizeof(system[0])) && !is_under(path, others, sizeof(others) / sizeof(others[0])));
}

// (a descriptor's path is the kernel's: whole, links followed)
static bool descriptor_on_system_volume(long fd)
{
	char path[1024] = "";
	long asked[8] = { fd, 50 /* F_GETPATH */, (long) path };
	return bsd(92 /* fcntl */, asked) == 0 && !strstr(path, "/..") && path_on_system_volume(path);
}

static bool on_system_volume(const char* path)
{
	if (!path)
		return false;
	if (strcmp(path, "/") == 0)
		return true;
	bool plain = path[0] == '/' && path[1] != '/' && !strstr(path, "/..");
	if (plain && !path_on_system_volume(path))
		return false;
	// (named there, or not by a plain path: where it really is, since a link there may lead out)
	long opening[8] = { (long) path, 0x8000 /* O_EVTONLY */ };
	long fd = bsd(5 /* open */, opening);
	if (fd < 0)
		return plain; // (one of root's own there; what can't be opened can't be checked either)
	bool found = descriptor_on_system_volume(fd);
	long closing[8] = { fd };
	bsd(6 /* close */, closing);
	return found;
}

// Whether a code directory's hash is that of one of the system's own programs. The root's list has them
// (/private/var/db/applehost-trusted: 20 bytes each, sorted; tools/image makes it from the root's files), for the
// trust cache a Mac's kernel is given at boot. Without a list every program is: a root made before there was one.
// (Said of every program, it made any signature Apple's: Gatekeeper accepted an app signed by nobody as "Apple System",
// and codesign passed one with a file added.)
static bool is_the_systems(const uint8_t* hash, uint64_t length)
{
	int fd = open("/private/var/db/applehost-trusted", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return true;
	bool found = false;
	long low = 0, high = lseek(fd, 0, SEEK_END) / 20;
	while (hash && length >= 20 && !found && low < high)
	{
		uint8_t entry[20];
		long middle = low + (high - low) / 2;
		if (pread(fd, entry, sizeof(entry), middle * 20) != sizeof(entry))
			break;
		int order = memcmp(hash, entry, sizeof(entry));
		found = order == 0;
		if (order < 0)
			high = middle;
		else
			low = middle + 1;
	}
	close(fd);
	return found;
}

// The hash of a program's code directory, which names the program to the system (its first 20 bytes: of its SHA-256,
// or its SHA-1 for an old one). False for a program with no signature.
static bool code_directory_hash(int fd, uint8_t hash[32])
{
	const long room = 0x1000000; // (32 bytes for each 4 KB of the program: enough for one of 2 GB)
	uint8_t* directory = scratch(room);
	long length = directory ? signature_blob(fd, 0xfade0c02u, directory, room) : 0;
	bool hashed = length >= 44 && length <= room;
	if (hashed && directory[37] == 1)
		CC_SHA1(directory, (uint32_t) length, hash);
	else if (hashed)
		CC_SHA256(directory, (uint32_t) length, hash);
	scratch_done(directory, room);
	return hashed;
}

// The UUID of a process's program: of the arm64e part of its file, which is the one that runs here. (Apple's
// programs carry a second part for newer processors, arm64e.x1; the emulation answered that one's, logd filed the
// program's log strings under it, and `log show` then put together messages out of the wrong strings.) Left as it
// is when the file cannot be read.
// Where the slice that runs here (arm64e) starts in a program's file: 0 in a file of one
static uint64_t slice_offset(int fd)
{
	uint8_t head[8], arch[20];
	uint64_t base = 0;
	if (pread(fd, head, sizeof(head), 0) != sizeof(head) || big32(head) != 0xcafebabe)
		return 0;
	uint32_t count = big32(head + 4);
	for (uint32_t i = 0; i < count && i < 204 /* (as many as fit in a page, as on XNU) */ && pread(fd, arch, sizeof(arch), 8 + 20 * (off_t) i) == sizeof(arch); i++)
	{
		bool arm64e = (big32(arch + 4) & 0xffffff) == 2;
		if (big32(arch) != 0x0100000c || (!arm64e && base))
			continue;
		base = big32(arch + 8);
		if (arm64e)
			break;
	}
	return base;
}

static uint64_t program_offset(int pid)
{
	struct program_said said;
	int fd = program_open(pid, &said);
	if (fd < 0)
		return 0;
	uint64_t base = slice_offset(fd);
	close(fd);
	return base;
}

static void program_uuid(int pid, uint8_t* uuid)
{
	struct program_said said;
	int fd = program_open(pid ? pid : (int) getpid(), &said);
	if (fd < 0)
		return;
	uint64_t base = slice_offset(fd);
	struct mach_header_64 mh;
	uint8_t* commands = scratch(COMMANDS_ROOM);
	if (commands && pread(fd, &mh, sizeof(mh), base) == sizeof(mh) && mh.magic == MH_MAGIC_64 && mh.sizeofcmds <= COMMANDS_ROOM
		&& pread(fd, commands, mh.sizeofcmds, base + sizeof(mh)) == (ssize_t) mh.sizeofcmds)
	{
		const struct load_command* lc = (const struct load_command*) commands;
		for (uint32_t i = 0; i < mh.ncmds && (const uint8_t*) lc + 24 <= commands + mh.sizeofcmds; i++,
			lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
			if (lc->cmd == LC_UUID)
			{
				memcpy(uuid, (const uint8_t*) lc + 8, 16);
				break;
			}
	}
	scratch_done(commands, COMMANDS_ROOM);
	close(fd);
}

// The platform and the SDK a program was built for, as its build version says (LC_BUILD_VERSION; the older LC_VERSION_MIN
// commands for what has none): 1 macOS, 2 iOS, 6 Mac Catalyst, 7 the iOS simulator and so on. What its file doesn't say stays.
static void program_built_for(int fd, uint32_t platform_and_sdk[2])
{
	uint64_t base = slice_offset(fd);
	struct mach_header_64 mh;
	uint8_t* commands = scratch(COMMANDS_ROOM);
	if (commands && pread(fd, &mh, sizeof(mh), base) == sizeof(mh) && mh.magic == MH_MAGIC_64 && mh.sizeofcmds <= COMMANDS_ROOM
		&& pread(fd, commands, mh.sizeofcmds, base + sizeof(mh)) == (ssize_t) mh.sizeofcmds)
	{
		const struct load_command* lc = (const struct load_command*) commands;
		for (uint32_t i = 0; i < mh.ncmds && (const uint8_t*) lc + 24 <= commands + mh.sizeofcmds; i++,
			lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
		{
			const bool build = lc->cmd == 0x32 /* LC_BUILD_VERSION */;
			const uint32_t older = lc->cmd == 0x24 /* LC_VERSION_MIN_MACOSX */ ? 1 : lc->cmd == 0x25 /* _IPHONEOS */ ? 2 : lc->cmd == 0x2f /* _TVOS */ ? 3 : lc->cmd == 0x30 /* _WATCHOS */ ? 4 : 0;
			if (build)
				memcpy(platform_and_sdk, (const uint8_t*) lc + 8, 4);
			else if (older)
				platform_and_sdk[0] = older;
			if (build || older)
				memcpy(platform_and_sdk + 1, (const uint8_t*) lc + (build ? 16 : 12), 4);
			if (build)
				break;
		}
	}
	scratch_done(commands, COMMANDS_ROOM);
}

// The platform of a running one: macOS for a program that says nothing.
static uint32_t program_platform(int pid)
{
	uint32_t built_for[2] = { 1, 0 };
	struct program_said said;
	int fd = program_open(pid ? pid : (int) getpid(), &said);
	if (fd < 0)
		return built_for[0];
	program_built_for(fd, built_for);
	close(fd);
	return built_for[0];
}

// ---------------------------------------------------------------------------------------------------------------------
// The cache

static uint64_t hex(const char** p)
{
	uint64_t v = 0;
	const char* s = *p;
	while (*s == ' ')
		s++;
	if (s[0] == '0' && s[1] == 'x')
		s += 2;
	for (;; s++)
	{
		int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
		if (d < 0)
			break;
		v = v * 16 + d;
	}
	*p = s;
	return v;
}

static bool map_cache(void)
{
	static char text[64 * 1024];
	int fd = open(BAKED "/map.txt", O_RDONLY);
	if (fd < 0)
		return false;
	ssize_t n = read(fd, text, sizeof(text) - 1);
	close(fd);
	if (n <= 0)
		return false;
	text[n] = 0;
	uint64_t dynamic = 0, dynamic_size = 0;
	int mapped = 0;
	// (the files are opened from their directory by Linux itself: through the emulation each open was a walk of its
	// path as well, five Linux calls a mapping for a hundred mappings at every process's start; now three)
	int directory = open(BAKED, O_RDONLY | O_DIRECTORY);
	if (directory < 0)
		return false;
	for (const char* line = text; *line;)
	{
		const char* end = strchr(line, '\n');
		if (!end)
			end = line + strlen(line);
		if (strncmp(line, "map ", 4) == 0)
		{
			char path[256];
			const char* p = line + 4;
			size_t len = 0;
			while (*p != ' ' && len < sizeof(path) - 1)
				path[len++] = *p++;
			path[len] = 0;
			uint64_t offset = hex(&p), address = hex(&p), size = hex(&p), init = hex(&p);
			long file = linux_syscall(directory, (long) path, 0 /* O_RDONLY */ | 02000000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
			if (file < 0)
			{
				LOG("applehost: cannot open " BAKED "/%s\n", path);
				close(directory);
				return false;
			}
			void* at = mmap((void*) address, size, (int) init & 7, MAP_FIXED | MAP_PRIVATE, (int) file, offset);
			linux_syscall(file, 0, 0, 0, 0, 0, 57 /* close */);
			if (at != (void*) address)
			{
				LOG("applehost: cannot map " BAKED "/%s at 0x%llx\n", path, address);
				close(directory);
				return false;
			}
			mapped++;
		}
		else if (strncmp(line, "direct ", 7) == 0)
		{
			// the stubs' own calls (dscbake.c): the page before their code holds the handler's address, its last word.
			// Always there, since the stubs branch to that code whatever this says: without a handler (0) the code
			// makes the trap.
			const char* p = line + 7;
			uint64_t code = hex(&p);
			uint64_t* page = mmap((void*) (code - 0x4000), 0x4000, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0);
			if (page != (uint64_t*) (code - 0x4000))
			{
				LOG("applehost: cannot map the page before the stubs' code at 0x%llx\n", code);
				return false;
			}
			direct_on = !verbose && !switch_file("no-direct");
			for (unsigned i = 0; direct_on && i < sizeof(kDirectCalls) / sizeof(kDirectCalls[0]); i++)
				direct_calls[kDirectCalls[i] >> 6] |= 1ull << (kDirectCalls[i] & 63);
			page[0x4000 / 8 - 1] = direct_on ? (uint64_t) direct_call : 0;
			mprotect(page, 0x4000, PROT_READ);
		}
		else if (strncmp(line, "base ", 5) == 0)
		{
			const char* p = line + 5;
			cache_base = hex(&p);
		}
		else if (strncmp(line, "size ", 5) == 0)
		{
			const char* p = line + 5;
			cache_size = hex(&p);
		}
		else if (strncmp(line, "dynamic ", 8) == 0)
		{
			const char* p = line + 8;
			dynamic = hex(&p);
			dynamic_size = hex(&p);
		}
		line = *end ? end + 1 : end;
	}
	close(directory);
	if (!cache_base || !mapped)
		return false;
	// the cache's dynamic data, which the first dyld of a Mac writes for the others: which file the cache is
	if (dynamic && dynamic_size >= 0x4000)
	{
		char* d = mmap((void*) dynamic, 0x4000, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0);
		if (d == (char*) dynamic)
		{
			struct stat st;
			memcpy(d, "dyld_data    v3", 16);
			if (stat(BAKED "/dyld_shared_cache_arm64e", &st) == 0)
			{
				uint32_t fsid[2] = { (uint32_t) st.st_dev, 0 };
				uint64_t inode = st.st_ino;
				cache_inode = inode;
				memcpy(d + 16, fsid, 8);
				memcpy(d + 24, &inode, 8);
			}
			uint32_t path_offset = 80;
			memcpy(d + 36, &path_offset, 4);
			strlcpy(d + 80, BAKED "/dyld_shared_cache_arm64e", 0x4000 - 80);
			mprotect(d, 0x4000, PROT_READ);
		}
	}
	if (verbose)
		LOG("applehost: the cache is mapped at 0x%llx (%d mappings)\n", cache_base, mapped);
	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Apple's dyld

// Maps the arm64e slice of a Mach-O file as XNU does at exec: a program (MH_EXECUTE) at the addresses it was linked for,
// a dyld (MH_DYLINKER) at `base`. Answers where its header is and, for a dyld, its entry point; false if the file is
// not such a file.
// (the file is the caller's to close)
static bool map_image(int fd, uint32_t filetype, uint64_t base, uint64_t* header, uint64_t* entry)
{
	if (fd < 0)
		return false;
	uint64_t slice = slice_offset(fd); // (a file for processors that aren't this one starts with no Mach-O header)
	static char commands[64 * 1024];
	struct mach_header_64 mh;
	if (pread(fd, &mh, sizeof(mh), slice) != sizeof(mh) || mh.magic != MH_MAGIC_64 || mh.filetype != filetype
		|| mh.cputype != CPU_TYPE_ARM64 || ((mh.cpusubtype & 0xffffff) != CPU_SUBTYPE_ARM64E && filetype != MH_EXECUTE)
		|| mh.sizeofcmds > sizeof(commands) || pread(fd, commands, mh.sizeofcmds, slice + sizeof(mh)) != mh.sizeofcmds)
		goto fail;
	*header = 0;
	*entry = 0;
	const struct load_command* lc = (const struct load_command*) commands;
	for (uint32_t i = 0; i < mh.ncmds; i++, lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
	{
		if (lc->cmd == LC_SEGMENT_64)
		{
			const struct segment_command_64* seg = (const struct segment_command_64*) lc;
			if (seg->vmsize == 0 || (seg->initprot == 0 && seg->filesize == 0)) // __PAGEZERO: nothing to map
				continue;
			uint64_t size = (seg->vmsize + 0x3fff) & ~0x3fffULL;
			// writable while it is patched; its own protection afterwards.
			// The file's pages themselves, privately, as a kernel maps a program: what is never written stays the
			// file's (the page cache's, shared by every process that runs the program) and is only brought in when
			// it is touched. It was read whole into memory of the process's own at every start: 58% of the time of
			// one `clang -c` went to reading clang's 100-odd MB and setting its pages up, and a build is thousands of
			// those. What the segment has beyond its bytes in the file is zero, as a kernel leaves it.
			char* at = MAP_FAILED;
			uint64_t file_pages = (seg->filesize + 0xfff) & ~0xfffULL;
			if (seg->filesize && (slice + seg->fileoff) % 0x1000 == 0 && file_pages <= size)
			{
				at = mmap((void*) (base + seg->vmaddr), file_pages, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE, fd, slice + seg->fileoff);
				if (at == (char*) (base + seg->vmaddr))
				{
					if (file_pages < size && mmap(at + file_pages, size - file_pages, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0) != at + file_pages)
						goto fail;
					if (seg->filesize < file_pages && seg->vmsize > seg->filesize)
						memset(at + seg->filesize, 0, file_pages - seg->filesize); // (the rest of the last page is the file's next bytes)
				}
				else
					at = MAP_FAILED;
			}
			if (at == MAP_FAILED)
			{
				// (a file whose segment does not start on a page: read, as before)
				at = mmap((void*) (base + seg->vmaddr), size, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0);
				if (at != (char*) (base + seg->vmaddr))
					goto fail;
				if (seg->filesize && pread(fd, at, seg->filesize, slice + seg->fileoff) != (ssize_t) seg->filesize)
					goto fail;
			}
			if (seg->fileoff == 0 && seg->filesize)
				*header = base + seg->vmaddr;
		}
		else if (lc->cmd == LC_UNIXTHREAD)
		{
			// arm_thread_state64: flavor, count, x0-x28, fp, lr, sp, pc
			const uint64_t* state = (const uint64_t*) ((const char*) lc + 16);
			*entry = base + state[32];
		}
	}
	if (!*header)
		return false;
	patch_image((const struct mach_header_64*) *header, base, true);
	lc = (const struct load_command*) commands;
	for (uint32_t i = 0; i < mh.ncmds; i++, lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
	{
		if (lc->cmd != LC_SEGMENT_64)
			continue;
		const struct segment_command_64* seg = (const struct segment_command_64*) lc;
		if (seg->vmsize && !(seg->initprot == 0 && seg->filesize == 0))
			mprotect((void*) (base + seg->vmaddr), (seg->vmsize + 0x3fff) & ~0x3fffULL, seg->initprot & 7);
	}
	return true;
fail:
	return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// The stack at exec: the program's header, argc, argv, envp and XNU's "apple" strings. mldr built one for Darling's
// dyld; Apple's dyld and libSystem want the strings XNU gives (libpthread stops at once without ptr_munge).

#define LINUX_NR_getrandom 278
#define MACH_TRAP_thread_self 27
static char apple_strings[8][96];
static uint64_t exec_vectors[16384];

static char* put(char* p, const char* text)
{
	while (*text)
		*p++ = *text++;
	*p = 0;
	return p;
}

static char* put_hex(char* p, uint64_t v)
{
	p = put(p, "0x");
	int digits = 1;
	for (uint64_t r = v >> 4; r; r >>= 4)
		digits++;
	for (int i = digits - 1; i >= 0; i--)
		*p++ = "0123456789abcdef"[(v >> (i * 4)) & 15];
	*p = 0;
	return p;
}

// Is a range of this process's memory mapped, and writable? Linux says of an address which mapping it is in, and
// what that allows, without the text of /proc/self/maps being read (PROCMAP_QUERY, Linux 6.11): the first and the
// last byte are asked about. "Yes" where Linux cannot be asked: as before, the emulation then writes and sees.
// (The descriptor is kept, for the process that opened it: a fork's child has the parent's, which speaks of the
// parent's memory, and opens its own. A daemon that closes every descriptor it did not open closes this one too,
// netbiosd for one: an answer that is neither yes nor "no mapping" has it opened again, once.)
static bool writable(uint64_t address, uint64_t length)
{
	static int maps = -1;
	static long maps_pid;
	long pid = linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */);
	const uint64_t ends[2] = { address, address + (length ? length - 1 : 0) };
	for (int attempt = 0; attempt < 2; attempt++)
	{
		if (maps < 0 || maps_pid != pid)
		{
			long fd = linux_syscall(-100, (long) "/proc/self/maps", 0 /* O_RDONLY */ | 02000000 /* O_CLOEXEC */, 0, 0, 0, 56 /* openat */);
			if (fd < 0)
				return true;
			// (above the descriptors a program counts on)
			long high = linux_syscall(fd, 1030 /* F_DUPFD_CLOEXEC */, 16000, 0, 0, 0, 25 /* fcntl */);
			if (high >= 0)
			{
				linux_syscall(fd, 0, 0, 0, 0, 0, 57 /* close */);
				fd = high;
			}
			maps = (int) fd;
			maps_pid = pid;
		}
		bool asked = true;
		for (int i = 0; i < 2 && asked; i++)
		{
			struct { uint64_t size, flags, address, start, end, vma_flags, page_size, offset, inode; uint32_t major, minor, name_size, build_size;
				uint64_t name, build; } query = { .size = 104, .address = ends[i] };
			long r = linux_syscall(maps, 0xC0686611 /* PROCMAP_QUERY */, (long) &query, 0, 0, 0, 29 /* ioctl */);
			if (r == -2 /* ENOENT: no mapping there */)
				return false;
			if (r < 0)
				asked = false;
			else if (!(query.vma_flags & 2 /* PROCMAP_QUERY_VMA_WRITABLE */))
				return false;
		}
		if (asked)
			return true;
		maps = -1; // (not ours any more, or not this at all: left as it is, whoever's it is now)
	}
	return true;
}

// The switches a root can hold for the processes started in it: files /private/var/db/applehost-<name> (no-direct,
// no-cdhash, verbose, faults, ...). Which of them exist is read once a process, in one listing of that directory:
// asked for one by one, each that is not there (all of them, as a rule) was a search of the directory for its name
// in another case, at every start of every program.
static bool switch_file(const char* name)
{
	static char names[16][24];
	static int count = -1;
	if (count < 0)
	{
		int found = 0;
		DIR* directory = opendir("/private/var/db");
		for (struct dirent* entry; directory && (entry = readdir(directory)); )
			if (strncmp(entry->d_name, "applehost-", 10) == 0 && strlen(entry->d_name + 10) < sizeof(names[0]) && found < 16)
				strcpy(names[found++], entry->d_name + 10);
		if (directory)
			closedir(directory);
		count = found;
	}
	for (int i = 0; i < count; i++)
		if (strcmp(names[i], name) == 0)
			return true;
	return false;
}

static bool has_key(const char** apple, const char* key)
{
	size_t n = strlen(key);
	for (; *apple; apple++)
		if (strncmp(*apple, key, n) == 0 && (*apple)[n] == '=')
			return true;
	return false;
}

// Where dyld's list of images is, told to the server before the program runs an instruction: the section
// __all_image_info of dyld's own file, as XNU takes it when it loads dyld (task_info(TASK_DYLD_INFO) answers with it
// from the process's first moment). The server waits to answer until it has been told. dyld's own report
// (PROC_INFO_CALL_SET_DYLD_IMAGES, passed on in unix_syscall) comes when it has loaded the program's libraries, and
// code that runs before that asks: MobileSafari in the simulator, of itself, which then waited for ever (once
// nothing of Darling's told the server first: applehost as one image).
static void tell_image_list(uint64_t dyld)
{
	const struct mach_header_64* mh = (const struct mach_header_64*) dyld;
	const struct load_command* lc = (const struct load_command*) (mh + 1);
	uint64_t text = 0, address = 0, size = 0;
	bool has_text = false;
	for (uint32_t i = 0; i < mh->ncmds; i++, lc = (const struct load_command*) ((const char*) lc + lc->cmdsize))
	{
		if (lc->cmd != LC_SEGMENT_64)
			continue;
		const struct segment_command_64* segment = (const struct segment_command_64*) lc;
		if (!has_text && strcmp(segment->segname, "__TEXT") == 0)
		{
			text = segment->vmaddr;
			has_text = true;
		}
		const struct section_64* section = (const struct section_64*) (segment + 1);
		for (uint32_t k = 0; k < segment->nsects; k++)
			if (strncmp(section[k].sectname, "__all_image_info", 16) == 0)
			{
				address = section[k].addr;
				size = section[k].size;
			}
	}
	if (verbose)
		LOG("applehost[%d]: dyld's image list (its section __all_image_info) is at 0x%llx, %llu bytes\n", trace_pid,
			(unsigned long long) (address ? address - text + dyld : 0), (unsigned long long) size);
	if (address && has_text)
		kernel->set_dyld_info(address - text + dyld, size);
}

// a copy of the stack's vectors below the stack mldr made (its strings stay where they are), with XNU's apple strings
// added, into exec_vectors; how many words
static char executable_path[1100];

static long exec_stack(uint64_t* sp, uint64_t program, const char* path)
{
	long argc = (long) sp[1];
	const char** argv = (const char**) &sp[2];
	const char** envp = argv + argc + 1;
	long envc = 0, applec = 0;
	while (envp[envc])
		envc++;
	const char** apple = envp + envc + 1;
	while (apple[applec])
		applec++;
	const char* added[8];
	int n = 0;
	// (Darling's libSystem has used up, and blanked, the two that follow)
	if (!has_key(apple, "stack_guard"))
	{
		uint64_t guard = 0;
		linux_syscall((long) &guard, sizeof(guard), 0, 0, 0, 0, LINUX_NR_getrandom);
		put_hex(put(apple_strings[n], "stack_guard="), guard & ~0xffull);
		added[n] = apple_strings[n];
		n++;
	}
	if (!has_key(apple, "malloc_entropy"))
	{
		uint64_t entropy[2] = { 0, 0 };
		linux_syscall((long) entropy, sizeof(entropy), 0, 0, 0, 0, LINUX_NR_getrandom);
		put_hex(put(put_hex(put(apple_strings[n], "malloc_entropy="), entropy[0]), ","), entropy[1]);
		added[n] = apple_strings[n];
		n++;
	}
	if (!has_key(apple, "ptr_munge"))
	{
		uint64_t token = 0;
		linux_syscall((long) &token, sizeof(token), 0, 0, 0, 0, LINUX_NR_getrandom);
		put_hex(put(apple_strings[n], "ptr_munge="), token | 1);
		added[n] = apple_strings[n];
		n++;
	}
	if (!has_key(apple, "th_port"))
	{
		long none[9] = { 0 };
		put_hex(put(apple_strings[n], "th_port="), (uint32_t) mach(MACH_TRAP_thread_self, none));
		added[n] = apple_strings[n];
		n++;
	}
	if (!has_key(apple, "main_stack"))
	{
		// the stack mldr made ends just below the commpage and grows down as far as the stack limit (8 MB by default)
		uint64_t top = ((uint64_t) sp + 0x3fff) & ~0x3fffull, size = 8ull << 20;
		char* p = put_hex(put(apple_strings[n], "main_stack="), top);
		p = put_hex(put(p, ","), size);
		p = put_hex(put(p, ","), top);
		put_hex(put(p, ","), size);
		added[n] = apple_strings[n];
		n++;
	}
	if (!has_key(apple, "arm64e_abi"))
	{
		put(apple_strings[n], "arm64e_abi=os");
		added[n] = apple_strings[n];
		n++;
	}
	if (!has_key(apple, "executable_boothash"))
	{
		// (XNU's is 20 bytes made from the program's code directory hash and the boot session; Darling's libmalloc has
		// used up and blanked the one mldr gave. Apple's libmalloc wants it in a hardened process and otherwise ends it
		// at once, "BUG IN LIBMALLOC: couldn't find executable_boothash": ReportCrash never ran, and a UI test's runner
		// waited its 300 s for "synchronizing with crash reporter". Random here, so not the same from run to run.)
		uint8_t hash[20] = { 0 };
		linux_syscall((long) hash, sizeof(hash), 0, 0, 0, 0, LINUX_NR_getrandom);
		char* p = put(apple_strings[n], "executable_boothash=");
		for (int i = 0; i < 20; i++)
		{
			*p++ = "0123456789abcdef"[hash[i] >> 4];
			*p++ = "0123456789abcdef"[hash[i] & 15];
		}
		*p = 0;
		added[n] = apple_strings[n];
		n++;
	}
	// executable_cdhash: the hash of the program's code directory, as XNU says it and as csops does here. mldr's is
	// random. dyld compares it with the one the shared cache recorded for each of the system's programs beside that
	// program's loaders, made when the cache was built ("PrebuiltLoader not used because cdHash does not match"
	// under DYLD_PRINT_LOADERS): with a hash that never matched, it worked out afresh at every start of every one of
	// them which libraries to load and what to bind, looking on disk for each.
	for (long i = 1; i < applec; i++)
	{
		uint8_t hash[32];
		if (strncmp(apple[i], "executable_cdhash=", 18) != 0 || strlen(apple[i]) != 18 + 40)
			continue;
		// (a file /private/var/db/applehost-no-cdhash leaves mldr's: to measure with and without)
		if (!switch_file("no-cdhash") && code_directory_hash(own_file, hash))
		{
			char* p = (char*) apple[i] + 18;
			for (int k = 0; k < 20; k++)
			{
				*p++ = "0123456789abcdef"[hash[k] >> 4];
				*p++ = "0123456789abcdef"[hash[k] & 15];
			}
		}
	}

	// built aside: this code is running on the very stack the vectors go to
	long words = 2 + (argc + 1) + (envc + 1) + (applec + n + 1);
	if (words > (long) (sizeof(exec_vectors) / sizeof(exec_vectors[0])))
	{
		LOG("applehost: too many arguments and environment variables (%ld words)\n", words);
		_exit(71);
	}
	uint64_t* p = exec_vectors;
	*p++ = program;
	*p++ = sp[1];
	for (long i = 0; i <= argc; i++)
		*p++ = (uint64_t) argv[i];
	// the environment as the program was given it: mldr hid its DYLD_ variables from Darling's dyld (which loaded
	// this program) by their first letter
	for (long i = 0; i < envc; i++)
	{
		if (strncmp(envp[i], "dYLD_", 5) == 0)
			((char*) envp[i])[0] = 'D';
		*p++ = (uint64_t) envp[i];
	}
	*p++ = 0;
	// XNU's first apple string
	put(put(executable_path, "executable_path="), strlen(path) < 1000 ? path : "");
	*p++ = (uint64_t) executable_path;
	for (long i = 1; i < applec; i++)
		if (apple[i][0])
			*p++ = (uint64_t) apple[i];
	for (int i = 0; i < n; i++)
	{
		*p++ = (uint64_t) added[i];
	}
	*p++ = 0;
	return p - exec_vectors;
}

// copies the vectors to the stack (below the ones mldr made) and jumps to Apple's dyld, as XNU leaves a new process:
// sp at the program's header, the registers clear. No stack of its own: it writes where its callers' frames are.
__attribute__((noreturn, naked)) static void enter(uint64_t entry, uint64_t* stack, uint64_t tsd, const uint64_t* vectors, long words)
{
	__asm__("sub x1, x1, x4, lsl #3\n"
			"and x1, x1, #~15\n"
			"mov x5, x1\n"
			"1: ldr x6, [x3], #8\n"
			"str x6, [x5], #8\n"
			"subs x4, x4, #1\n"
			"b.ne 1b\n"
			"msr tpidr_el0, x2\n"
			"mov sp, x1\n"
			"mov x16, x0\n"
			"mov x0, #0\n"
			"mov x1, #0\n"
			"mov x2, #0\n"
			"mov x3, #0\n"
			"mov x4, #0\n"
			"mov x5, #0\n"
			"mov x6, #0\n"
			"mov x29, #0\n"
			"mov x30, #0\n"
			"br x16\n");
}

int main(int argc, const char** argv, const char** envp, const char** apple)
{
#ifdef APPLEHOST_ONE_IMAGE
	// No libpthread of Darling's has made the first thread's TSD: its block is one of this program's, laid out as
	// the other threads' are, before the first call of the emulation that fails (errno is in it).
	static uint64_t first_block[KERNEL_TSD_SIZE / 8];
	kernel = __darling_applehost_interface();
	darling_tsd_offset = 224;
	uint64_t* first_tsd = kernel_identity(0, (uint64_t) first_block);
#endif
	for (const char** e = envp; *e; e++)
		if (strncmp(*e, "APPLEHOST_VERBOSE=", 18) == 0)
			verbose = true;
	for (const char** e = envp; *e; e++)
		if (strncmp(*e, QUARANTINE_VARIABLE, sizeof(QUARANTINE_VARIABLE) - 1) == 0)
		{
			quarantine_inherit(*e + sizeof(QUARANTINE_VARIABLE) - 1);
			for (const char** rest = e; (rest[0] = rest[1]); rest++)
				;
			break;
		}
	for (const char** e = envp; *e; e++)
		if (strncmp(*e, AUDIT_VARIABLE, sizeof(AUDIT_VARIABLE) - 1) == 0)
		{
			// (started into an audit session: see audit_spawn. The program does not see the variable.)
			audit_inherited = (int32_t) atol(*e + sizeof(AUDIT_VARIABLE) - 1);
			for (const char** rest = e; (rest[0] = rest[1]); rest++)
				;
			break;
		}
	// (the root can ask too, for the processes launchd starts: it gives them an environment of their own and closes
	// their descriptors. Their trace goes to a file of the host.)
	bool by_root = !verbose && switch_file("verbose");
#ifdef APPLEHOST_ONE_IMAGE
	// (the emulation's own notes go to the server only where the root asks for them: patch-kernel.py)
	extern int __darling_kprintf_on;
	__darling_kprintf_on = switch_file("kprintf");
#endif
	if (by_root)
		verbose = trace_terse = log_shared = true;
	if (by_root)
	{
		// the file's first line, if it has one: processes with that in an argument get the full trace
		char pattern[128] = "";
		int fd = open("/private/var/db/applehost-verbose", O_RDONLY);
		if (fd >= 0)
		{
			long n = read(fd, pattern, sizeof(pattern) - 1);
			close(fd);
			pattern[n > 0 ? n : 0] = 0;
			char* end = strchr(pattern, '\n');
			if (end)
				*end = 0;
		}
		for (int i = 0; pattern[0] && i < argc; i++)
			if (strstr(argv[i], pattern))
				trace_terse = false;
	}
	if (verbose)
	{
		// descriptor 200, kept across exec: the log of the process that started this one, if it had one
		if (linux_syscall(LOG_FD, 1 /* F_GETFD */, 0, 0, 0, 0, LINUX_NR_fcntl) >= 0)
			log_fd = LOG_FD;
		else if (by_root)
		{
			int fd = open("/Volumes/SystemRoot/tmp/applehost-trace.log", O_WRONLY | O_APPEND | O_CREAT, 0644);
			if (fd >= 0)
			{
				if (linux_syscall(fd, 0 /* F_DUPFD */, LOG_FD, 0, 0, 0, LINUX_NR_fcntl) == LOG_FD)
					log_fd = LOG_FD;
				close(fd);
			}
		}
		else if (linux_syscall(2, 0 /* F_DUPFD */, LOG_FD, 0, 0, 0, LINUX_NR_fcntl) == LOG_FD)
			log_fd = LOG_FD;
	}
	// the program: the one mldr was asked to run (executable_path), not this one
	// (the first apple string; Darling's dyld has taken its "executable_path=" off)
	const char* path = apple[0];
	if (path && strncmp(path, "executable_path=", 16) == 0)
		path += 16;
	if (path && path[0] != '/')
		path = NULL;
	if (!path)
	{
		LOG("applehost: started without a program (it is started by mldr, in place of a program of Apple's macOS)\n");
		for (const char** a = apple; *a; a++)
			LOG("applehost:   apple: %s\n", *a);
		for (int i = 0; i < argc; i++)
			LOG("applehost:   argv[%d]: %s\n", i, argv[i]);
		return 71;
	}
	trace_pid = getpid();
	if (verbose)
		LOG("applehost[%d]: %s %s %s\n", trace_pid, path, argc > 1 ? argv[1] : "", argc > 2 ? argv[2] : "");
	keep_stderr = verbose && getpid() == 1;
	{
		// <root>/private/var/db/applehost-watch: a string to watch for in this process's memory
		int fd = verbose ? open("/private/var/db/applehost-watch", O_RDONLY) : -1;
		if (fd >= 0)
		{
			ssize_t n = read(fd, watch_pattern, sizeof(watch_pattern) - 1);
			close(fd);
			watch_pattern[n > 0 ? n : 0] = 0;
			// (lines after the string: check every so many calls, from this call on every call)
			char* line = strchr(watch_pattern, '\n');
			if (line)
			{
				*line++ = 0;
				watch_every = atol(line) > 0 ? atol(line) : 50;
				line = strchr(line, '\n');
				if (line)
					watch_closely_from = atol(line + 1);
			}
		}
	}
	kernel = __darling_applehost_interface();
	audit_start();
	*kernel->apple_userland = true;
#ifndef APPLEHOST_ONE_IMAGE
	// Darling's libpthread's TSD, in its thread structure
	// (slot 0 of a thread's TSD holds its pthread_self)
	extern void* pthread_self(void);
	uint64_t self = (uint64_t) pthread_self();
	// (not its first field, the structure's signature: the thread's address under a mask that can come out zero)
	for (int i = 1; i < 512; i++)
		if (((const uint64_t*) self)[i] == self)
		{
			darling_tsd_offset = i * 8;
			break;
		}
#endif
	if (!map_cache())
	{
		LOG("applehost: cannot map the dyld cache of " BAKED "\n");
		return 71;
	}
	{
		static char plist[4096];
		int fd = open("/System/Library/CoreServices/SystemVersion.plist", O_RDONLY);
		ssize_t n = fd >= 0 ? read(fd, plist, sizeof(plist) - 1) : -1;
		if (fd >= 0)
			close(fd);
		const char* key = n > 0 ? strstr(plist, "<key>ProductBuildVersion</key>") : NULL;
		const char* value = key ? strstr(key, "<string>") : NULL;
		if (value)
			for (int i = 0; i < 30 && value[8 + i] && value[8 + i] != '<'; i++)
				os_build[i] = value[8 + i];
		key = n > 0 ? strstr(plist, "<key>ProductVersion</key>") : NULL;
		value = key ? strstr(key, "<string>") : NULL;
		int version = own_sysctl_index("kern.osproductversion", 21);
		if (value && version >= 0)
		{
			int i = 0;
			for (; i < 30 && value[8 + i] && value[8 + i] != '<'; i++)
				own_sysctls[version].value[i] = value[8 + i];
			own_sysctls[version].value[i] = 0;
			own_sysctls[version].length = i + 1;
		}
	}
	uint64_t program = 0, dyld = 0, entry = 0, unused = 0;
	own_file = open(path, O_RDONLY | O_CLOEXEC);
	if (!map_image(own_file, MH_EXECUTE, 0, &program, &unused))
	{
		LOG("applehost: %s is not an arm64e program\n", path);
		return 71;
	}
	// (the very file that was mapped, before anybody can ask about the process or stop it)
	struct program_said own = { .said = true };
	struct file_key own_key = { 0 };
	own_as_it_is(&own, &own_key);
	uint64_t signature_offset = 0, signature_length = 0;
	signature_place(own_file, &signature_offset, &signature_length);
	if (kernel->set_program_file(own_file, own.words[0], own.words[1], own.words[2], own.words[3], own.status, signature_offset, signature_length) != 0)
	{
		last_words("process %ld does not run: the server doesn't take the file of %s\n", linux_syscall(0, 0, 0, 0, 0, 0, 172 /* getpid */), path);
		return 71;
	}
	{
		char text[160] = { 0 };
		int fd = verbose ? open("/private/var/db/applehost-probe", O_RDONLY) : -1;
		if (fd >= 0)
		{
			read(fd, text, sizeof(text) - 1);
			close(fd);
			const char* p = text;
			for (int i = 0; i < 4; i++)
			{
				uint64_t address = hex(&p);
				uint32_t* instruction = (uint32_t*) address;
				uint64_t page = address & ~0x3fffull;
				if (address && mprotect((void*) page, 0x4000, PROT_READ | PROT_WRITE) == 0)
				{
					if ((*instruction & 0xffe0ffe0) == 0xaa0003e0) // mov xD, xS
					{
						probe_instructions[i] = *instruction;
						*instruction = 0xd4001001; // svc #0x80
						probe_addresses[i] = address;
					}
					mprotect((void*) page, 0x4000, PROT_READ | PROT_EXEC);
				}
				if (*p != ' ')
					break;
			}
			while (*p == '\n' && probe_field_count < 8)
			{
				p++;
				if (!*p)
					break;
				probe_fields[probe_field_count].reg = (int) hex(&p);
				probe_fields[probe_field_count].off1 = (long) hex(&p);
				probe_fields[probe_field_count].off2 = *p == ' ' ? (long) hex(&p) : -1;
				probe_field_count++;
			}
		}
	}
	int dyld_file = open(BAKED "/dyld", O_RDONLY | O_CLOEXEC);
	bool mapped = map_image(dyld_file, MH_DYLINKER, APPLE_DYLD_BASE, &dyld, &entry);
	if (!mapped)
	{
		close(dyld_file);
		dyld_file = open("/usr/lib/dyld", O_RDONLY | O_CLOEXEC);
		mapped = map_image(dyld_file, MH_DYLINKER, APPLE_DYLD_BASE, &dyld, &entry);
	}
	close(dyld_file);
	if (!mapped)
	{
		LOG("applehost: no arm64e dyld at " BAKED "/dyld or /usr/lib/dyld\n");
		return 71;
	}
	tell_image_list(dyld);
#ifdef APPLEHOST_ONE_IMAGE
	// (from here on the process is what it will be: what it asks the server about itself is known. patch-kernel.py)
	extern int __darling_self_known;
	__darling_self_known = 1;
	// What Darling's dyld did at its start: a process spawned to start suspended (POSIX_SPAWN_START_SUSPENDED) is
	// stopped (by darlingserver, below), until whoever spawned it lets it go (task_resume); one that is traced already raises SIGTRAP for its tracer. Here,
	// before the program's first instruction, and not before the server has been told where the image list is (just
	// above): whoever holds a process stopped at its start looks at it first, its image list among the rest, and
	// the server answers that only once it knows. (Stopped before that, xcodebuild's test runner stayed stopped:
	// "The test runner hung before establishing connection".)
	{
		bool suspended = false;
		int tracer = 0;
		// (darlingserver stops a process spawned to start suspended itself, while answering started_suspended, so
		// that a task_resume before or after finds it in order and lets it go, as XNU's task_resume does; it
		// answers true then, and there's nothing more to do here: the process goes on once it is continued)
		if (kernel->started_suspended(&suspended) == 0 && suspended)
			;
		else if (kernel->get_tracer(&tracer) == 0 && tracer != 0)
		{
			long args[9] = { getpid(), 5 /* SIGTRAP */, 0 };
			bsd(37 /* kill */, args);
		}
	}
#endif
	// (after the server knows the process, as a Mac's is there while the person is asked: `open` returns)
	signature_check_program(own_file, path);
	{
		// (what was looked at is what the server was told)
		struct program_said now = { .said = true };
		struct file_key key = { 0 };
		own_as_it_is(&now, &key);
		if (key.key != own_key.key || memcmp(now.hash, own.hash, sizeof(now.hash)) != 0 || now.status != own.status)
			signature_kill("%s was written to while it started%.*s", path, "", 0);
	}
	quarantine_hold(own_file, path);
	long tid = linux_syscall(0, 0, 0, 0, 0, 0, LINUX_NR_gettid);
	struct thread_entry* t = thread_entry(tid, true);
	t->native_tp = get_tp();
	t->apple_tsd = (uint64_t) zero_tsd;
#ifdef APPLEHOST_ONE_IMAGE
	t->kernel_tsd = first_tsd;
#else
	t->kernel_tsd = (uint64_t*) (self + darling_tsd_offset);
#endif
	{
		// the first thread's stack for the emulation (see serve_call), above a page that stops a run past its end
		char* stack = mmap((void*) 0x4e0000000000ull, HOST_STACK_SIZE + 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
		if (stack != MAP_FAILED)
		{
			mprotect(stack, 0x4000, PROT_NONE);
			t->host_stack = (uint64_t) stack + HOST_STACK_SIZE + 0x4000;
			t->host_bottom = (uint64_t) stack + 0x4000;
		}
	}
	*kernel->thread_adopt = thread_adopt_hook;
	if (kernel->thread_ports)
		*kernel->thread_ports = thread_ports_hook;
	if (kernel->user_state)
		*kernel->user_state = user_state_hook;
	*kernel->signal_enter = signal_enter;
	*kernel->signal_exit = signal_exit;
	*kernel->app_handler_enter = app_handler_enter;
	*kernel->app_handler_exit = app_handler_exit;
	if (!trap_system_calls())
		return 71;
	// <root>/private/var/db/applehost-faults holds a word: a program with it in its path says its faults (to its
	// standard error, where a build shows them) without the rest of the trace, which a Java server does not survive
	bool say_faults = verbose;
	if (!say_faults)
	{
		char word[64] = "";
		int fd = switch_file("faults") ? open("/private/var/db/applehost-faults", O_RDONLY) : -1;
		if (fd >= 0)
		{
			long n = read(fd, word, sizeof(word) - 1);
			close(fd);
			word[n > 0 ? n : 0] = 0;
			char* end = strchr(word, '\n');
			if (end)
				*end = 0;
			say_faults = word[0] && argc > 0 && strstr(argv[0], word);
		}
	}
	if (say_faults)
		report_faults();
	if (changed_count)
		changed_program_close((const struct mach_header_64*) program);
	if (verbose)
		LOG("applehost: the program at 0x%llx, Apple's dyld at 0x%llx, entry 0x%llx\n", program, dyld, entry);
	// the stack mldr built (the program's header, argc, argv, envp, apple), remade for Apple's dyld
	long words = exec_stack((uint64_t*) (argv - 2), program, path);
	close(own_file);
	enter(entry, (uint64_t*) (argv - 2), t->apple_tsd, exec_vectors, words);
}
