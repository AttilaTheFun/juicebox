// Calls about a range of memory that doesn't start at a page's start: what they answer, and which pages they reach. And munmap
// made with something in the registers after its two arguments. memory-ranges.mac.txt is its output on macOS 27.0.1.
//   memory-ranges print      says the lines
//   memory-ranges <file>     compares
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
static long PAGE;
static char lines[200][120]; static int count; static int ends[2];
static char *pages(void) { char *p = mmap(0, 4 * PAGE, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0); memset(p, 'x', 4 * PAGE); return p; }
// what is left of the four: '-' not there, 'r' to read only, 'w' also to write; '0' where it reads as zero
static char *state(char *p) {
	static char out[8]; char c;
	for (int i = 0; i < 4; i++) {
		if (write(ends[1], p + i * PAGE + 9, 1) != 1) { out[i] = '-'; continue; }
		read(ends[0], &c, 1); write(ends[1], &c, 1);
		out[i] = read(ends[0], p + i * PAGE + 9, 1) == 1 ? c ? 'w' : '0' : (read(ends[0], &c, 1), 'r'); }
	return out; }
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
int main(int n, char **a) {
	static const struct { const char *name; int kind, value; } calls[] = { { "munmap", 0, 0 }, { "mprotect to read", 1, PROT_READ }, { "msync", 2, MS_SYNC }, { "msync, asynchronous", 2, MS_ASYNC },
		{ "madvise normal", 3, 0 }, { "madvise will need", 3, 3 }, { "madvise don't need", 3, 4 }, { "madvise free", 3, 5 }, { "madvise zero wired", 3, 6 }, { "madvise reusable", 3, 7 },
		{ "madvise reuse", 3, 8 }, { "madvise zero", 3, 11 }, { "madvise 99", 3, 99 } };
	static const struct { const char *name; int from, pages, length; } ranges[] = { { "a page", 0, 1, 0 }, { "a page, one byte on", 1, 1, 0 }, { "a page, 1 KB on", 1024, 1, 0 },
		{ "1 KB, 1 KB on", 1024, 0, 1024 }, { "a byte", 0, 0, 1 }, { "nothing", 0, 0, 0 }, { "a page and a byte", 0, 1, 1 }, { "nothing, one byte on", 1, 0, 0 } };
	PAGE = getpagesize(); // (16 KB on a Mac, 4 in juicebox)
	char path[] = "/tmp/memory-ranges.XXXXXX"; int file = mkstemp(path); unlink(path); ftruncate(file, 4 * PAGE); pipe(ends);
	for (unsigned c = 0; c < sizeof calls / sizeof *calls; c++) for (unsigned r = 0; r < sizeof ranges / sizeof *ranges; r++) {
		char *p = calls[c].kind == 2 ? mmap(0, 4 * PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0) : pages(), *at = p + PAGE + ranges[r].from; long l = ranges[r].pages * PAGE + ranges[r].length; int s; errno = 0;
		if (calls[c].kind == 2) memset(p, 'x', 4 * PAGE);
		switch (calls[c].kind) { case 0: s = munmap(at, l); break; case 1: s = mprotect(at, l, calls[c].value); break; case 2: s = msync(at, l, calls[c].value); break; default: s = madvise(at, l, calls[c].value); }
		int e = s ? errno : 0; // (what "free" leaves in a page is not said by a Mac: it may be there still)
		int may = calls[c].kind == 3 && (calls[c].value == 5 || calls[c].value == 7 || calls[c].value == 4);
		snprintf(lines[count++], 120, "%s, %s: %d errno %d, %s", calls[c].name, ranges[r].name, s, e, may ? "-" : state(p)); munmap(p, 4 * PAGE); }
	// (4, 0 and a file that has no signature: what mmap would take as code)
	int code = n > 0 ? open("/tmp/memory-ranges.code", O_CREAT | O_TRUNC | O_RDWR, 0755) : -1; static const unsigned head[8] = { 0xfeedfacf, 0x100000c, 0, 2, 0, 0, 0, 0 };
	write(code, head, sizeof head); ftruncate(code, PAGE); unlink("/tmp/memory-ranges.code");
	char *p = pages(); int s = syscall(SYS_munmap, p + PAGE, (long) PAGE, 4L, 0L, (long) code); snprintf(lines[count++], 120, "munmap with 4, 0, a program: %d, %s", s, state(p));
	p = pages(); s = syscall(SYS_mprotect, p + PAGE, (long) PAGE, 1L, 0L, (long) code); snprintf(lines[count++], 120, "mprotect with 1, 0, a program: %d, %s", s, state(p));
	FILE *mac = n > 1 && strcmp(a[1], "print") ? fopen(a[1], "r") : NULL; int wrong = 0; char line[200];
	if (n > 1 && strcmp(a[1], "print") && !mac) { perror(a[1]); return 1; }
	for (int i = 0; i < count; i++) {
		if (!mac) { puts(lines[i]); continue; }
		if (!fgets(line, sizeof line, mac)) line[0] = 0;
		line[strcspn(line, "\n")] = 0;
		if (strcmp(line, lines[i])) { printf("WRONG: a Mac: %s\n        here: %s\n", line, lines[i]); wrong++; } }
	if (mac) printf("%s %d lines, %d not the Mac's\n", wrong ? "WRONG" : "ok   ", count, wrong);
	return wrong != 0; }
