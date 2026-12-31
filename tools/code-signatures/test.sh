#!/bin/bash
# The reading of code signatures (code-signatures.h), on Linux: tools/code-signatures/test.sh [Mach-O file...]
here=$(cd "$(dirname "$0")" && pwd); work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; CC=${CC:-clang}
# (applehost's own SHA, with the names it has there)
{ echo '#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define CC_SHA1 test_sha1
#define CC_SHA256 test_sha256'; sed -n '/^\/\/ ---- SHA-1 and SHA-256/,/^\/\/ ---- the start/p' "$here/../../applehost-libc.c"; } > "$work/sha.c"
# (with the address and undefined behaviour sanitizers, where a compiler has them; in CI one must)
checks=
for c in "$CC" /opt/swift/usr/bin/clang; do
	echo 'int main(void) { return 0; }' > "$work/empty.c"
	if "$c" -fsanitize=address,undefined -o "$work/empty" "$work/empty.c" 2> /dev/null && "$work/empty"; then CC=$c; checks="-g -fsanitize=address,undefined -fno-sanitize-recover=all"; break; fi
done
echo "${checks:-without sanitizers}"
[ -n "$checks" ] || [ -z "$CI" ] || exit 1
"$CC" -O1 -Wall -Werror $checks -o "$work/test" "$here/test.c" "$work/sha.c" && ASAN_OPTIONS=detect_leaks=0 "$work/test" "$@"
