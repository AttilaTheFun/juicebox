// large-signature: a large program's signature names it, as a small one's does.
//
// The kernel answers who a process is from its code directory: its identifier (csops 11) and that directory's hash
// (csops 5). The directory grows with the program, 32 bytes a page. juicebox read it into 256 KB and, for a longer one,
// said there was no identifier (ENOENT). secinitd then turned the program away, and a sandboxed app with one (Nimbus'
// is 440 KB) stopped in libsecinit before its main: "Trace/BPT trap: 5", with nothing said.
//
//   xcrun clang -O1 -o /tmp/large-signature large-signature.c && /tmp/large-signature
//
// It holds 40 MB of padding, signs a copy of itself ad hoc in 4 KB pages (a directory of over 300 KB) and runs that.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int csops(pid_t pid, unsigned int operation, void* buffer, size_t size);

__asm__(".section __TEXT,__const\n.globl _padding\n_padding:\n.space 0x2800000, 0x5a\n.text\n");
extern const char padding[];

#define IDENTIFIER "org.juicebox.large-signature"

int main(int argc, char** argv) {
	if (argc < 2) {
		char command[4096], copy[1024];
		snprintf(copy, sizeof copy, "/tmp/large-signature-%d", (int)getpid());
		snprintf(command, sizeof command,
			"cp '%s' '%s' && codesign -f -s - -i " IDENTIFIER " --pagesize 4096 '%s' 2>/dev/null && '%s' signed; r=$?; rm -f '%s'; exit $r",
			argv[0], copy, copy, copy, copy);
		return system(command) == 0 ? 0 : 1;
	}
	int wrong = padding[0] != 0x5a;
	char name[8 + 256] = { 0 };
	int r = csops(0, 11, name, sizeof name);
	int right = r == 0 && strcmp(name + 8, IDENTIFIER) == 0;
	printf("identifier: %d, \"%s\"%s%s\n", r, name + 8, r ? " errno " : "", r ? strerror(errno) : "");
	wrong += !right;
	uint8_t hash[20] = { 0 }, none[20] = { 0 };
	r = csops(0, 5, hash, sizeof hash);
	right = r == 0 && memcmp(hash, none, sizeof hash) != 0;
	printf("hash: %d, %s\n", r, right ? "there" : "none");
	wrong += !right;
	printf("%s\n", wrong ? "WRONG" : "right");
	return wrong ? 1 : 0;
}
