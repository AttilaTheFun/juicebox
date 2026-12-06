// The kernel side's clock against the program's own. gettimeofday answers the mach time of its moment as well (its
// third argument), which the emulation takes from its own mach_absolute_time; the program reads the counter itself
// (the commpage's user timebase). The kernel's value must lie between two readings the program takes around the
// call. When the kernel side's clock was changed to read the counter too, an `isb; mrs` in one assembly string read
// nothing (';' begins a comment in a Mach-O assembler): its clock was a constant, every timer of every daemon was
// due at once, and the idle system ran at a load of 12. This says so in a second.
// xcrun clang -O1 -o kernel-clock kernel-clock.c && ./kernel-clock     (exit status 0, "in order" six times)
#include <mach/mach_time.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/time.h>
#include <unistd.h>

static int gettimeofday_with_mach(struct timeval* tv, uint64_t* mach)
{
	register long x0 __asm__("x0") = (long) tv;
	register long x1 __asm__("x1") = 0;
	register long x2 __asm__("x2") = (long) mach;
	register long x16 __asm__("x16") = 116;
	__asm__ volatile("svc #0x80" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x16) : "memory", "cc");
	return (int) x0;
}

int main(void)
{
	int wrong = 0;
	for (int i = 0; i < 6; i++)
	{
		struct timeval tv;
		uint64_t kernel = 0;
		uint64_t before = mach_absolute_time();
		gettimeofday_with_mach(&tv, &kernel);
		uint64_t after = mach_absolute_time();
		// (a Mac's kernel leaves the third argument alone when the commpage serves the time of day: nothing to compare)
		int ok = kernel == 0 || (kernel + 2 >= before && kernel <= after + 2);
		printf("before %llu, the kernel's %+lld, after %+lld: %s\n", (unsigned long long) before, kernel ? (long long) (kernel - before) : 0,
			(long long) (after - before), kernel == 0 ? "not said" : ok ? "in order" : "OUT OF ORDER");
		wrong += !ok;
		usleep(100000);
	}
	return wrong != 0;
}
