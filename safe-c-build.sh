#!/bin/bash
# Builds lz4's test programs and CLI in up to four variants, into safe-c-build/<variant>/:
#   up     upstream $BASE (a git worktree), Apple clang
#   plain  this branch, Apple clang
#   safec  this branch, the in-scope library files ($SAFE_FILES) compiled with the Safe C
#          compiler ($SAFE_FLAGS); tests, programs and the other library files plain
#   asan   upstream with -fsanitize=address (oracle for memory errors)
# Each variant gets: fuzzer, frametest, fullbench, lz4 (CLI), datagen.
# Usage: ./safe-c-build.sh [variant...]   (default: up plain safec)
#   OPT=-O3 (default) sets the optimization level of every variant.
set -u
cd "$(dirname "$0")"
ROOT=$PWD
BASE=v1.11.1
CC=/usr/bin/clang
SAFEC=${SAFEC_CC:-$HOME/git/llvm-safe-c-fam/build.snap-lz4/bin/clang}
SAFE_FLAGS=${SAFE_FLAGS-"-fsafe-c -mllvm -safe-c-ownership=false -Wno-unused-unsafe"}  # repros/03 for the -W
SAFE_FILES=${SAFE_FILES-"lz4 lz4hc lz4frame xxhash"}
OPT=${OPT:--O3}
export SDKROOT=${SDKROOT:-$(xcrun --show-sdk-path)}
B=$ROOT/safe-c-build
mkdir -p "$B"
[ -d "$B/upstream-src" ] || git worktree add --detach "$B/upstream-src" "$BASE" >/dev/null 2>&1 ||
  { echo "FAIL: worktree $BASE"; exit 1; }

# upstream's test flags (tests/Makefile), with asserts on (LZ4_DEBUG=1)
TFLAGS="-g -DLZ4_DEBUG=1 -DXXH_NAMESPACE=LZ4_ -DLZ4_STATIC_LINKING_ONLY -DLZ4_HC_STATIC_LINKING_ONLY -DLZ4F_STATIC_LINKING_ONLY"
WFLAGS="-Wall -Wextra -Wundef -Wcast-qual -Wshadow -Wstrict-prototypes -Wpointer-arith"
LIBS="lz4 lz4hc lz4frame xxhash lz4file"
fail=0

build() { # variant
  local v=$1 src=$ROOT cc=$CC extra="" o=$B/$1
  [ "$v" = up ] || [ "$v" = asan ] && src=$B/upstream-src
  [ "$v" = asan ] && extra="-fsanitize=address -fno-omit-frame-pointer"
  rm -rf "$o"; mkdir -p "$o/obj"
  local inc="-I$src/lib -I$src/programs -I$src/tests/tools"
  local pids=""
  for f in $LIBS; do
    if [ "$v" = safec ] && [[ " $SAFE_FILES " == *" $f "* ]]; then
      $SAFEC $SAFE_FLAGS $OPT $TFLAGS $inc -c "$src/lib/$f.c" -o "$o/obj/$f.o" 2>"$o/obj/$f.log" &
    else
      $cc $OPT $extra $TFLAGS $WFLAGS $inc -c "$src/lib/$f.c" -o "$o/obj/$f.o" 2>"$o/obj/$f.log" &
    fi
    pids="$pids $!"
  done
  for p in tests/fuzz/fuzzer tests/fuzz/frametest tests/bench/fullbench tests/tools/datagen \
           tests/tools/datagencli tests/tools/loremOut programs/lorem programs/timefn \
           programs/bench programs/lz4cli programs/lz4io programs/util programs/threadpool; do
    [ -f "$src/$p.c" ] || continue
    $cc $OPT $extra $TFLAGS -w $inc -c "$src/$p.c" -o "$o/obj/$(basename "$p").o" 2>"$o/obj/$(basename "$p").log" &
    pids="$pids $!"
  done
  for p in $pids; do wait "$p" || true; done
  for f in $LIBS; do
    [ -f "$o/obj/$f.o" ] || { head -20 "$o/obj/$f.log"; echo "FAIL: $v lib/$f.c"; fail=1; return; }
  done
  local L="$o/obj/lz4.o $o/obj/lz4hc.o $o/obj/xxhash.o"
  $cc $extra "$o/obj/fuzzer.o" $L -o "$o/fuzzer" &&
  $cc $extra "$o/obj/frametest.o" "$o/obj/lz4frame.o" $L -o "$o/frametest" &&
  $cc $extra "$o/obj/fullbench.o" "$o/obj/lz4frame.o" $L -o "$o/fullbench" &&
  $cc $extra "$o/obj/datagen.o" "$o/obj/datagencli.o" "$o/obj/loremOut.o" "$o/obj/lorem.o" -o "$o/datagen" &&
  $cc $extra "$o"/obj/{lz4cli,lz4io,bench,util,timefn,lorem,threadpool}.o "$o/obj/lz4frame.o" "$o/obj/lz4file.o" $L \
      -o "$o/lz4" || { echo "FAIL: link $v"; fail=1; return; }
  echo "built $v"
}

VARIANTS=${*:-up plain safec}
for v in $VARIANTS; do build "$v"; done
exit $fail
