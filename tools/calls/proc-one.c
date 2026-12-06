// kern.proc.pid.<pid>: one process, by its pid. The emulation walked all of /proc for it and filled in every process
// (12,000 Linux calls an answer with 400 processes up); xcrun asks twice a run. This asks for this process (one entry,
// with its pid, its parent and its name), for its parent, for a pid nobody has (no entry and no error, as on a Mac),
// and for the size alone, and says what an answer costs.
// xcrun clang -O1 -o proc-one proc-one.c && ./proc-one     (exit status 0; a Mac answers in about 1 µs)
#include <mach/mach_time.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

static int ask(pid_t pid, struct kinfo_proc* out, size_t* length)
{
	int name[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, pid };
	return sysctl(name, 4, out, length, NULL, 0);
}

int main(void)
{
	int wrong = 0;
	struct kinfo_proc info;
	size_t length = sizeof(info);

	memset(&info, 0, sizeof(info));
	int result = ask(getpid(), &info, &length);
	int ok = result == 0 && length == sizeof(info) && info.kp_proc.p_pid == getpid() && info.kp_eproc.e_ppid == getppid()
		&& strcmp(info.kp_proc.p_comm, "proc-one") == 0;
	printf("this process: result %d, length %zu, pid %d, parent %d, name %s: %s\n", result, length, info.kp_proc.p_pid,
		info.kp_eproc.e_ppid, info.kp_proc.p_comm, ok ? "right" : "WRONG");
	wrong += !ok;

	length = sizeof(info);
	memset(&info, 0, sizeof(info));
	result = ask(getppid(), &info, &length);
	ok = result == 0 && length == sizeof(info) && info.kp_proc.p_pid == getppid() && info.kp_proc.p_comm[0] != 0;
	printf("its parent: result %d, length %zu, pid %d, name %s: %s\n", result, length, info.kp_proc.p_pid, info.kp_proc.p_comm,
		ok ? "right" : "WRONG");
	wrong += !ok;

	length = sizeof(info);
	result = ask(99998, &info, &length);
	ok = result == 0 && length == 0;
	printf("a pid nobody has: result %d, length %zu: %s\n", result, length, ok ? "right" : "WRONG");
	wrong += !ok;

	length = 0;
	result = ask(getpid(), NULL, &length);
	ok = result == 0 && length >= sizeof(info);
	printf("the size alone: result %d, length %zu: %s\n", result, length, ok ? "right" : "WRONG");
	wrong += !ok;

	mach_timebase_info_data_t timebase;
	mach_timebase_info(&timebase);
	uint64_t start = mach_absolute_time();
	for (int i = 0; i < 200; i++)
	{
		length = sizeof(info);
		ask(getppid(), &info, &length);
	}
	uint64_t each = (mach_absolute_time() - start) * timebase.numer / timebase.denom / 200;
	printf("an answer: %llu.%llu µs\n", (unsigned long long) (each / 1000), (unsigned long long) (each % 1000 / 100));
	return wrong != 0;
}
