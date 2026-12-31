// what a program with flags of its own may set: libquarantine's calls and setxattr, on a file that has no flag and on one that has
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dlfcn.h>
#include <sys/xattr.h>
#include <sys/wait.h>
#include <sys/stat.h>
#define N "com.apple.quarantine"
#define CALL(type, name, ...) ((type (*)())dlsym(RTLD_DEFAULT, "_" #name))(__VA_ARGS__)
static const char *has(const char *p) { static char v[300]; long n = getxattr(p, N, v, 299, 0, 0); if (n < 0) return "none"; v[n] = 0; char *t = strchr(v, ';'); if (t && strncmp(t + 1, "65000000", 8) && strncmp(t + 1, "00000000", 8)) { memmove(t + 4, strchr(t + 1, ';') ?: "", strlen(strchr(t + 1, ';') ?: "") + 1); memcpy(t + 1, "now", 3); } return v; }
int main(void) {
	int owns[] = { 0, 1, 2, 3, 4, 6 }, sets[] = { 0x0001, 0x0083, 0x00c3, 0x0086 }; const char *before[] = { NULL, "0083;65000000;Safari;", "00c1;65000000;Safari;" };
	setvbuf(stdout, NULL, _IONBF, 0); dlopen("/usr/lib/system/libquarantine.dylib", RTLD_NOW); char d[] = "/tmp/own.XXXXXX"; chdir(mkdtemp(d));
	for (int o = 0; o < 6; o++) for (int b = 0; b < 3; b++) {
		printf("own flags %d, the file: %s\n", owns[o], before[b] ?: "none");
		for (int s = 0; s < 6; s++) for (int by = 0; by < 2; by++) {
			if (s > 3 && by) continue;
			unlink("f"); close(open("f", O_CREAT | O_WRONLY, 0644)); if (before[b]) setxattr("f", N, before[b], strlen(before[b]), 0, 0);
			int st; fflush(stdout);
			if (!fork()) {
				if (owns[o]) { void *p = CALL(void *, qtn_proc_alloc); CALL(int, qtn_proc_set_flags, p, (unsigned)owns[o]); CALL(int, qtn_proc_set_identifier, p, "tester"); if (CALL(int, qtn_proc_apply_to_self, p)) printf("  own flags refused\n"); }
				int r; errno = 0;
				if (s == 4) { r = removexattr("f", N, 0); printf("  removexattr: %d errno %d", r, errno); }
				else if (s == 5) { int c = open("g", O_CREAT | O_TRUNC | O_WRONLY, 0644); close(c); r = access("g", F_OK); printf("  a new file: %s", has("g")); unlink("g"); }
				else if (by) { char v[64]; sprintf(v, "%04x;65000000;Chrome;", sets[s]); r = setxattr("f", N, v, strlen(v), 0, 0); printf("  setxattr %04x: %d errno %d", sets[s], r, r ? errno : 0); }
				else { void *f = CALL(void *, qtn_file_alloc); CALL(int, qtn_file_set_flags, f, sets[s]); CALL(int, qtn_file_set_identifier, f, "Chrome"); CALL(int, qtn_file_set_timestamp, f, (long)0x65000000); r = CALL(int, qtn_file_apply_to_path, f, "f"); printf("  libquarantine %04x: %d", sets[s], r); }
				_exit(0);
			}
			wait(&st); if (st) printf(" (ended with %d)", st); printf(" -> %s\n", has("f"));
		}
	}
	return 0; }
