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
	// (a table of 256 MB, written first so that every page of it is there: the reads then cost what finding a page
	// costs the processor, which depends on how big the pages are)
	static uint32_t table[1 << 26];
	STEP("first touch of 256 MB (a table)", for (long i = 0; i < (1 << 26); i += 256) table[i] = (uint32_t) i;)
	STEP("random reads in 256 MB (50M)", { uint64_t y = x | 1; uint32_t sum = 0; for (long i = 0; i < 50000000; i++) { y ^= y << 13; y ^= y >> 7; y ^= y << 17; sum += table[y & ((1 << 26) - 1)]; } x = sum; })
	STEP("random reads in 1 MB (50M)", { uint64_t y = x | 1; uint32_t sum = 0; for (long i = 0; i < 50000000; i++) { y ^= y << 13; y ^= y >> 7; y ^= y << 17; sum += table[y & ((1 << 18) - 1)]; } x = sum; })
	STEP("first touch of 512 MB (mmap)", { volatile char* p = mmap(0, 512 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); for (long i = 0; i < (512 << 20); i += 4096) p[i] = 1; munmap((void*) p, 512 << 20); })
	STEP("malloc/free 64 KB x 200000, touched", for (long i = 0; i < 200000; i++) { volatile char* p = malloc(65536); p[0] = p[32768] = 1; x += p[0]; free((void*) p); })
	STEP("malloc/free 2 MB x 2000, touched", for (long i = 0; i < 2000; i++) { volatile char* p = malloc(2 << 20); for (long j = 0; j < (2 << 20); j += 4096) p[j] = 1; x += p[4096]; free((void*) p); })
	STEP("malloc 1 KB x 2000000, kept, touched", { static char* kept[2000000]; for (long i = 0; i < 2000000; i++) { kept[i] = malloc(1024); kept[i][0] = kept[i][512] = 1; } for (long i = 0; i < 2000000; i++) free(kept[i]); })
	STEP("stat x 200000", { struct stat st; for (long i = 0; i < 200000; i++) stat("/usr/include/stdio.h", &st); })
	STEP("stat of nothing x 200000", { struct stat st; for (long i = 0; i < 200000; i++) stat("/usr/include/nothing-here.h", &st); })
	STEP("open+read+close x 50000", { char b[4096]; for (long i = 0; i < 50000; i++) { int f = open("/usr/share/dict/words", O_RDONLY); read(f, b, sizeof(b)); close(f); } })
	// (what a build system's sandbox does for every action: a tree of links made, looked through, and taken down)
	char directory[64], name[128], other[128];
	snprintf(directory, sizeof(directory), "/tmp/costs.%d", (int) getpid());
	mkdir(directory, 0755);
	STEP("symlink x 20000", for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/l%ld", directory, i); symlink("/usr/include/stdio.h", name); })
	STEP("lstat of a link x 20000", { struct stat st; for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/l%ld", directory, i); lstat(name, &st); } })
	STEP("stat through a link x 20000", { struct stat st; for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/l%ld", directory, i); stat(name, &st); } })
	STEP("readlink x 20000", { char b[256]; for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/l%ld", directory, i); x += readlink(name, b, sizeof(b)); } })
	STEP("rename x 20000", for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/l%ld", directory, i); snprintf(other, sizeof(other), "%s/m%ld", directory, i); rename(name, other); })
	STEP("unlink x 20000", for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/m%ld", directory, i); unlink(name); })
	STEP("mkdir + rmdir x 20000", for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/d%ld", directory, i); mkdir(name, 0755); rmdir(name); })
	STEP("create + write + close + unlink x 20000", for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/f%ld", directory, i); int f = open(name, O_WRONLY | O_CREAT, 0644); write(f, name, 64); close(f); unlink(name); })
	// (and the same links as a sandbox has them: 1000 directories of 20, made, renamed and taken down)
	STEP("mkdir x 1000", for (long d = 0; d < 1000; d++) { snprintf(name, sizeof(name), "%s/d%ld", directory, d); mkdir(name, 0755); })
	STEP("symlink x 20000, 20 a directory", for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/d%ld/l%ld", directory, i / 20, i % 20); symlink("/usr/include/stdio.h", name); })
	STEP("rename x 20000, 20 a directory", for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/d%ld/l%ld", directory, i / 20, i % 20); snprintf(other, sizeof(other), "%s/d%ld/m%ld", directory, i / 20, i % 20); rename(name, other); })
	STEP("unlink x 20000, 20 a directory", for (long i = 0; i < 20000; i++) { snprintf(name, sizeof(name), "%s/d%ld/m%ld", directory, i / 20, i % 20); unlink(name); })
	STEP("rmdir x 1000", for (long d = 0; d < 1000; d++) { snprintf(name, sizeof(name), "%s/d%ld", directory, d); rmdir(name); })
	rmdir(directory);
	STEP("getpid x 1000000", for (long i = 0; i < 1000000; i++) x += getppid();)
	return 0;
}
