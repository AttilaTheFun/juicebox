#!/bin/bash
# Builds applehost, above 2^46 (the kernel side's code is there), with the Darling build's own SDK and ld64 (as
# scripts/build-simhost-arm64.sh builds x86Sim's simhost).
# One image: applehost.c, the objects of Darling's emulation as its build made them for libsystem_kernel.dylib (the
# emulation, libsyscall, libkqueue), and applehost-libc.c for what those took from the rest of Darling's libSystem.
# mldr loads it as it is: no dyld of Darling's runs and none of its libraries is loaded (45 of them, at every start
# of every program, before): 22% less time for a start.
# APPLEHOST_DYNAMIC=1 builds it as it was until 2026-12-07 instead: a program of Darling's, which Darling's dyld loads
# with Darling's libSystem (its libraries from Darling's own tree, whatever root the process is in:
# LC_DYLD_ENVIRONMENT; dyld takes no DYLD_ROOT_PATH from a load command). The way back, should the one image fail
# somewhere: `APPLEHOST_DYNAMIC=1 bash build-applehost.sh`, nothing else to rebuild.
#   build-applehost.sh [darling checkout] [output]
set -e
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
D=${1:-$([ -d "$HOME/darling-juicebox/.git" ] && echo "$HOME/darling-juicebox" || echo "$HOME/darling")}
OUT=${2:-/usr/local/libexec/darling/usr/libexec/darling/applehost}
SDK=$D/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk
SDKB=$D/build/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk
LD=$D/build/src/external/cctools-port/cctools/ld64/src/aarch64-apple-darwin20-ld
CFLAGS=(-target arm64-apple-macos11 -nostdinc -isystem "$(clang -print-resource-dir)/include" -isystem "$SDKB/usr/include" -isystem "$SDK/usr/include"
	-O1 -Wall -Wno-deprecated-declarations -fno-stack-protector)
# (which commits it is from is said in the program itself; "-changed": with changes to its own sources beside the commit's)
commit() { git -C "$1" rev-parse HEAD 2> /dev/null || echo unknown; }
CHANGED=$(git -C "$HERE" diff --quiet HEAD -- applehost.c applehost-libc.c code-signatures.h build-applehost.sh 2> /dev/null || echo -changed)
FROM="juicebox $(commit "$HERE")$CHANGED, Darling $(commit "$D")"
CFLAGS+=("-DAPPLEHOST_BUILT_FROM=\"$FROM\"")
if [ -n "$APPLEHOST_DYNAMIC" ]; then
	clang "${CFLAGS[@]}" --ld-path="$LD" -nostdlib -o "$OUT.new" "$HERE/applehost.c" \
		-L/usr/local/libexec/darling/usr/lib -lSystem -Wl,-syslibroot,/usr/local/libexec/darling -Wl,-image_base,0x470000000000 \
		-Wl,-dyld_env,DYLD_LIBRARY_PATH=/Volumes/SystemRoot/usr/local/libexec/darling/usr/lib/system:/Volumes/SystemRoot/usr/local/libexec/darling/usr/lib
	# (usr/lib/system first: 34 of the 39 libraries every process loads are there. Darling's dyld looks for each library's
	# name in these directories in turn, and a miss is dear: it then takes the path's realpath, which in the emulation is a
	# getattrlist for each of its nine parts and a statfs, 90 Linux calls, before it goes on to the next directory. With
	# usr/lib first that was 34 misses at every process's start, 2,900 of its 10,500 calls. No name is in both.)
else
	WORK=$(mktemp -d)
	trap 'rm -rf "$WORK"' EXIT
	K=$D/build/src/external/xnu/darling/src/libsystem_kernel
	# The emulation's objects, made one with -r first: what they keep to themselves (their own malloc and strlen, which
	# go through tables applehost-libc.c fills in) is then no longer in the way of the functions of those names here.
	find "$K/emulation/CMakeFiles/emulation.dir" "$K/libsyscall/CMakeFiles/libsyscall.dir" "$K/libsyscall/CMakeFiles/libsyscall_64.dir" \
		"$K/libsyscall/CMakeFiles/libsyscall_dynamic.dir" "$K/CMakeFiles/simcompat.dir" "$D/build/src/external/libkqueue/CMakeFiles/kqueue.dir" \
		-name '*.o' | sort > "$WORK/objects"
	[ "$(wc -l < "$WORK/objects")" -gt 900 ] || { echo "build-applehost: the emulation's objects are not in $D/build (found $(wc -l < "$WORK/objects"))" >&2; exit 1; }
	"$LD" -r -arch arm64 -o "$WORK/emulation.o" -filelist "$WORK/objects" 2> "$WORK/ld.err" || { cat "$WORK/ld.err" >&2; exit 1; }
	clang "${CFLAGS[@]}" -DAPPLEHOST_ONE_IMAGE -c -o "$WORK/applehost.o" "$HERE/applehost.c"
	# (-fno-builtin: a loop that copies bytes must not be turned into a call of memcpy, which it is)
	clang "${CFLAGS[@]}" -fno-builtin -Wno-unused-parameter -c -o "$WORK/libc.o" "$HERE/applehost-libc.c"
	"$LD" -static -arch arm64 -e start -image_base 0x470000000000 -o "$OUT.new" "$WORK/applehost.o" "$WORK/libc.o" "$WORK/emulation.o" \
		"$D/build/src/libsimple-darling/liblibsimple_darling.a" 2> "$WORK/ld.err" || { cat "$WORK/ld.err" >&2; exit 1; }
fi
mv "$OUT.new" "$OUT"
file "$OUT" | cut -c1-120
grep -aoE "applehost built from juicebox [0-9a-z-]+, Darling [0-9a-z]+" "$OUT"
