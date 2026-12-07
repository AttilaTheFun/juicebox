// What the things a compiler does cost, one by one: pure compute, reads all over a big table, the first touch of
// fresh memory, malloc and free of big blocks, and the small calls (stat, open, read). For telling apart, beside a
// Mac, a slower processor from slower memory from slower calls.
// xcrun clang -O2 -o costs costs.c && ./costs
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <fcntl.h>
#include <unistd.h>
static double now(void) { struct timeval t; gettimeofday(&t, 0); return t.tv_sec + t.tv_usec / 1e6; }
static void cpu(double* u, double* s) { struct rusage r; getrusage(RUSAGE_SELF, &r); *u = r.ru_utime.tv_sec + r.ru_utime.tv_usec / 1e6; *s = r.ru_stime.tv_sec + r.ru_stime.tv_usec / 1e6; }
#define STEP(name, body) { double a = now(), u0, s0, u1, s1; cpu(&u0, &s0); body; cpu(&u1, &s1); printf("%-34s real %.3f user %.3f sys %.3f\n", name, now() - a, u1 - u0, s1 - s0); }
int main(void)
{
	volatile uint64_t x = 88172645463325252ull;
	STEP("compute (400M xorshift)", for (long i = 0; i < 400000000; i++) { uint64_t y = x; y ^= y << 13; y ^= y >> 7; y ^= y << 17; x = y; })
	static uint32_t table[1 << 24];
	STEP("random reads of 64 MB (20M)", { uint64_t y = x; uint32_t sum = 0; for (long i = 0; i < 20000000; i++) { y ^= y << 13; y ^= y >> 7; y ^= y << 17; sum += table[y & ((1 << 24) - 1)]; } x = sum; })
	STEP("first touch of 512 MB (mmap)", { char* p = mmap(0, 512 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); for (long i = 0; i < (512 << 20); i += 4096) p[i] = 1; munmap(p, 512 << 20); })
	STEP("malloc/free 64 KB x 200000, touched", for (long i = 0; i < 200000; i++) { char* p = malloc(65536); p[0] = p[32768] = 1; free(p); })
	STEP("malloc/free 2 MB x 2000, touched", for (long i = 0; i < 2000; i++) { char* p = malloc(2 << 20); for (long j = 0; j < (2 << 20); j += 16384) p[j] = 1; free(p); })
	STEP("stat x 200000", { struct stat st; for (long i = 0; i < 200000; i++) stat("/usr/include/stdio.h", &st); })
	STEP("stat of nothing x 200000", { struct stat st; for (long i = 0; i < 200000; i++) stat("/usr/include/nothing-here.h", &st); })
	STEP("open+read+close x 50000", { char b[4096]; for (long i = 0; i < 50000; i++) { int f = open("/usr/share/dict/words", O_RDONLY); read(f, b, sizeof(b)); close(f); } })
	STEP("getpid x 1000000", for (long i = 0; i < 1000000; i++) x += getppid();)
	return 0;
}
