// What Apple's malloc counts on when it takes freed memory again, and what a malloc and free cost. Run in the
// container and on a Mac: xcrun clang -O1 -o reuse reuse.c && ./reuse
// - blocks that malloc hands out may hold what was last written to them (on a Mac most do; here none did while
//   MADV_FREE_REUSABLE threw the pages away): nothing may count on either;
// - blocks from calloc are clear, always (malloc asks for MADV_ZERO, or clears them itself);
// - the time of 400,000 malloc and free of 64 KB: 0.06 s on a Mac VM.
// With applehost's trace on (/private/var/db/applehost-verbose, first line "reuse"), `grep "bsd 75 ("` shows the
// advice: 7 (MADV_FREE_REUSABLE) at each free, 11 (MADV_ZERO) at each calloc.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(void)
{
	enum { kBlock = 64 * 1024, kBlocks = 2000, kRounds = 50 };
	static void* blocks[kBlocks];
	int kept = 0, unclear = 0;
	for (int round = 0; round < kRounds; round++)
	{
		for (int i = 0; i < kBlocks; i++)
		{
			unsigned char* block = blocks[i] = malloc(kBlock);
			for (int at = 0; at < kBlock; at += 4096)
				kept += block[at] == 0xAB;
			memset(block, 0xAB, kBlock);
		}
		for (int i = 0; i < kBlocks; i++)
			free(blocks[i]);
	}
	printf("pages from malloc that held what was last written: %d of %d\n", kept, kRounds * kBlocks * (kBlock / 4096));
	for (int round = 0; round < kRounds; round++)
	{
		for (int i = 0; i < kBlocks; i++)
		{
			unsigned char* block = blocks[i] = calloc(1, kBlock);
			for (int at = 0; at < kBlock; at += 4096)
				unclear += block[at] != 0;
			memset(block, 0xAB, kBlock);
		}
		for (int i = 0; i < kBlocks; i++)
			free(blocks[i]);
	}
	printf("pages from calloc that were not clear: %d (must be 0)\n", unclear);
	double start = now();
	for (int round = 0; round < 200; round++)
	{
		for (int i = 0; i < kBlocks; i++)
			((char*) (blocks[i] = malloc(kBlock)))[0] = 1;
		for (int i = 0; i < kBlocks; i++)
			free(blocks[i]);
	}
	printf("400,000 malloc and free of 64 KB: %.2f s\n", now() - start);
	return unclear != 0;
}
