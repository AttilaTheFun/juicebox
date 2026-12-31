// The flag (com.apple.quarantine) of a mounted disk image, for disk-image-flag.sh: read and set by a program that has a flag of its own
//   get <volume>    set <own flag> <flag> <volume>    write <own flag> <flag> <file>    remove <own flag> <file>    run <own flag> <program ...>
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/xattr.h>
#include <unistd.h>
#define NAME "com.apple.quarantine"
#define CALL(type, name, ...) ((type (*)())dlsym(RTLD_DEFAULT, "_" #name))(__VA_ARGS__)

static void own(const char *flags) {
	unsigned value = strtoul(flags, NULL, 16);
	if (!value) return;
	void *process = CALL(void *, qtn_proc_alloc);
	CALL(int, qtn_proc_set_flags, process, value); CALL(int, qtn_proc_set_identifier, process, "own");
	if (CALL(int, qtn_proc_apply_to_self, process)) { puts("own flag refused"); exit(2); }
}
static void said(int result) { if (result) printf("%s\n", strerror(errno)); else puts("done"); }

int main(int count, char **given) {
	dlopen("/usr/lib/system/libquarantine.dylib", RTLD_NOW);
	const char *what = count > 2 ? given[1] : "";
	if (!strcmp(what, "get")) {
		void *flag = CALL(void *, qtn_file_alloc);
		if (CALL(int, qtn_file_init_with_mount_point, flag, given[2])) puts("none");
		else printf("%04x by %s\n", CALL(unsigned, qtn_file_get_flags, flag), CALL(const char *, qtn_file_get_identifier, flag));
	} else if (!strcmp(what, "set") && count == 5) {
		own(given[2]);
		void *flag = CALL(void *, qtn_file_alloc);
		CALL(int, qtn_file_set_flags, flag, (unsigned)strtoul(given[3], NULL, 16)); CALL(int, qtn_file_set_identifier, flag, "Chrome"); CALL(int, qtn_file_set_timestamp, flag, (long)0x65000000);
		puts(CALL(int, qtn_file_apply_to_mount_point, flag, given[4]) ? "refused" : "done");
	} else if (!strcmp(what, "write") && count == 5) {
		own(given[2]);
		char text[64]; snprintf(text, sizeof(text), "%s;65000000;Chrome;", given[3]);
		said(setxattr(given[4], NAME, text, strlen(text), 0, 0));
	} else if (!strcmp(what, "remove") && count == 4) {
		own(given[2]);
		said(removexattr(given[3], NAME, 0));
	} else if (!strcmp(what, "run") && count > 3) {
		own(given[2]);
		execv(given[3], given + 3); said(1);
	} else return 100;
	return 0;
}
