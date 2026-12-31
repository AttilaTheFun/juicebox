#!/bin/bash
# The status a running program has from its code signature (csops, operation 0), as a program that checks another one asks for it: the
# hardened runtime, whether it may be debugged. Line by line as on a Mac (code-status.mac.txt is this script's output on macOS 27.0.1).
# In macOS:
#   juicebox-ci run --timeout 120 -- tools/calls/code-status.sh        compares, and exits with 0 when every line is the Mac's
#   tools/calls/code-status.sh --print                                 prints its lines instead
here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d /tmp/code-status.XXXXXX) && cd "$W" || exit 2; trap 'cd /; rm -rf "$W"' EXIT
cat > p.c <<'C'
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
int csops(pid_t, unsigned, void*, size_t);
static const struct { uint32_t bit; const char* name; } names[] = { { 0x1, "valid" }, { 0x2, "adhoc" }, { 0x4, "get-task-allow" }, { 0x8, "installer" },
	{ 0x10, "forced-lv" }, { 0x20, "invalid-allowed" }, { 0x100, "hard" }, { 0x200, "kill" }, { 0x400, "check-expiration" }, { 0x800, "restrict" },
	{ 0x1000, "enforcement" }, { 0x2000, "require-lv" }, { 0x4000, "entitlements" }, { 0x8000, "nvram" }, { 0x10000, "runtime" }, { 0x20000, "linker-signed" },
	{ 0x100000, "exec-hard" }, { 0x200000, "exec-kill" }, { 0x400000, "exec-enforcement" }, { 0x800000, "exec-inherit-sip" }, { 0x1000000, "killed" },
	{ 0x2000000, "platform-dyld" }, { 0x4000000, "platform" }, { 0x8000000, "platform-path" }, { 0x10000000, "debugged" }, { 0x20000000, "signed" }, { 0x40000000, "dev-code" }, { 0x80000000, "datavault" } };
static void say(const char* what, pid_t pid)
{
	uint32_t status = 0;
	if (csops(pid, 0, &status, 4) != 0) { printf("%s: errno %d\n", what, errno); return; }
	printf("%s: 0x%08x", what, status);
	for (unsigned i = 0; i < sizeof names / sizeof *names; i++) if (status & names[i].bit) printf(" %s", names[i].name);
	printf("\n");
}
static void nothing(int signal) {}
int main(int argc, char** argv)
{
	signal(SIGUSR1, nothing);
	if (argc > 1 && strcmp(argv[1], "wait") == 0) { write(1, "x", 1); for (;;) { pause(); say("itself", 0); fflush(stdout); } } // (at each SIGUSR1)
	if (argc > 2 && strcmp(argv[1], "pid") == 0) { say("another", atoi(argv[2])); return 0; }
	if (argc > 2 && strcmp(argv[1], "of") == 0) { // of <program> [argument]...: the status another process sees
		pid_t child = fork();
		if (child == 0) { execv(argv[2], argv + 2); _exit(127); }
		usleep(700000);
		say(argv[2], child); kill(child, SIGKILL); int s; waitpid(child, &s, 0); return 0;
	}
	say("itself", 0); return 0;
}
C
xcrun clang -O1 -w -o p p.c || exit 2
signed_as() { # <name> <codesign's options> [entitlement]...
	local name=$1 options=$2 e=; shift 2; cp p q
	if [ $# -gt 0 ]; then { echo '<plist version="1.0"><dict>'; for e; do echo "<key>$e</key><true/>"; done; echo '</dict></plist>'; } > e.plist; options="$options --entitlements e.plist"; fi
	codesign -s - -f -i dev.juicebox.q $options q 2> /dev/null || { echo "$name: not signed"; return; }
	mv q "$name"; echo "$name: $("./$name" 2>&1; e=$?; [ $e = 0 ] || echo "exit $e")"
}
{
echo "the linker's signature: $(./p)"
signed_as "ad hoc" ""
signed_as "hardened runtime" "-o runtime"
signed_as "hard" "-o hard"
signed_as "kill" "-o kill"
signed_as "hard and kill" "-o hard,kill"
signed_as "library validation" "-o library"
signed_as "restrict" "-o restrict"
signed_as "expires" "-o expires"
signed_as "all of them" "-o runtime,hard,kill,library,restrict,expires"
signed_as "an entitlement" "" com.apple.security.x
signed_as "com.apple.security.get-task-allow" "" com.apple.security.get-task-allow
signed_as "runtime and com.apple.security.get-task-allow" "-o runtime" com.apple.security.get-task-allow
for e in disable-library-validation allow-jit allow-unsigned-executable-memory disable-executable-page-protection allow-dyld-environment-variables debugger; do
	signed_as "runtime and cs.$e" "-o runtime" "com.apple.security.cs.$e"
done
echo "== seen by another process"
for k in "ad hoc" "hardened runtime" "an entitlement" com.apple.security.get-task-allow; do echo "$k: $(./p of "$W/$k" wait | sed 's/^x*//; s/^[^:]*: //')"; done
# (of the system's own programs only what a check of them asks for: whether they're valid, the system's, and closed to a debugger)
for s in "/bin/sleep 9" "/usr/bin/tail -f /dev/null" "/usr/bin/perl -e sleep(9)" "/usr/bin/caffeinate -t 9"; do ./p of $s 2> /dev/null | grep -a '^/' | tr ' ' '\n' | grep -xE '/.*:|valid|get-task-allow|platform|signed' | xargs echo; done
echo "== after something became of its file"
pair() { rm -rf d e; mkdir d; signed_as d/one "$1" $3 > /dev/null; signed_as d/two "$2" $4 > /dev/null; } # <options of one, of two> <entitlement of one, of two>
after() { # <what> <command>: the status of one as it runs, once the command has run
	local what=$1 pid= i=; pair "${kind[@]}"; : > out; ./d/one wait > out & pid=$!
	for i in $(seq 100); do [ -s out ] && break; sleep 0.1; done; eval "$2"; echo "$what: $(./p pid $pid)"; kill -USR1 $pid
	for i in $(seq 100); do grep -qa signed out && break; sleep 0.1; done; echo "$what: $(sed 's/^x*//' out)"; kill -9 $pid; wait $pid 2> /dev/null
}
for k in "-o runtime||" "||com.apple.security.get-task-allow" "|-o runtime|"; do
	kind=("$(echo "$k" | cut -d'|' -f1)" "$(echo "$k" | cut -d'|' -f2)" "$(echo "$k" | cut -d'|' -f3)"); echo "one is signed with '${kind[0]}${kind[2]}', two with '${kind[1]}'"
	after "nothing" :
	after "renamed" "mv d/one d/moved"
	after "replaced by two" "mv d/two d/one"
	after "removed" "rm d/one"
	after "renamed, and two put there" "mv d/one d/moved; mv d/two d/one"
	after "its folder renamed" "mv d e"
done
} > all.txt
[ "$1" != --print ] || { cat all.txt; exit 0; }
diff "$here/code-status.mac.txt" all.txt && echo "ok    code-status: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac"
