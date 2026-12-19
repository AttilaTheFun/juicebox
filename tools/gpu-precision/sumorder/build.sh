#!/bin/zsh
# sumorder build (a Mac with the Metal toolchain): <set>.metal at -O0, without -O0's optnone/noinline (so passes, and
# the back end, treat it as any library), then mem2reg only: the sums stay as written. Writes <set>.metallib and
# <set>.ll, the AIR the back end receives.
set -e
B=$(dirname $(xcrun -sdk macosx -f metal))
xcrun -sdk macosx metal -O0 -c $1.metal -o $1.O0.air
$B/air-opt -S $1.O0.air -o $1.O0.ll
sed -E 's/ optnone//; s/ noinline//' $1.O0.ll > $1.O0s.ll
$B/air-opt -passes=mem2reg -S $1.O0s.ll -o $1.ll
$B/air-as $1.ll -o $1.air
xcrun -sdk macosx metallib $1.air -o $1.metallib
