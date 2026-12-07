// Which allocator a process has: the name of the zone that hands out blocks of a few sizes, and what a free and a
// new malloc of each size cost. A Mac's answer beside this one's says whether libmalloc chose the same allocator
// here (it chooses at a process's start, from what the system tells it).
// xcrun clang -O2 -o which-malloc which-malloc.c && ./which-malloc
#include <malloc/malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/sysctl.h>
#include <sys/time.h>

static double now(void) { struct timeval t; gettimeofday(&t, 0); return t.tv_sec + t.tv_usec / 1e6; }

int main(void)
{
	uint64_t memory = 0;
	size_t length = sizeof(memory);
	sysctlbyname("hw.memsize", &memory, &length, NULL, 0);
	int cpus = 0;
	length = sizeof(cpus);
	sysctlbyname("hw.ncpu", &cpus, &length, NULL, 0);
	printf("memory %llu MB, %d processors, default zone \"%s\"\n", (unsigned long long) (memory >> 20), cpus,
		malloc_get_zone_name(malloc_default_zone()));
	static const size_t sizes[] = { 64, 1024, 16384, 65536, 1 << 20, 2 << 20, 16 << 20 };
	for (int s = 0; s < 7; s++)
	{
		volatile char* block = malloc(sizes[s]);
		malloc_zone_t* zone = malloc_zone_from_ptr((void*) block);
		size_t good = malloc_size((void*) block);
		free((void*) block);
		int rounds = sizes[s] >= (1 << 20) ? 2000 : 200000;
		double start = now();
		for (int i = 0; i < rounds; i++)
		{
			block = malloc(sizes[s]);
			block[0] = 1;
			block[sizes[s] / 2] = 1;
			free((void*) block);
		}
		printf("%9zu bytes: zone \"%s\", %zu usable, malloc + 2 touches + free %.2f µs\n", sizes[s],
			zone ? malloc_get_zone_name(zone) : "none", good, (now() - start) / rounds * 1e6);
	}
	return 0;
}
