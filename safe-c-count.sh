#!/bin/bash
# Safe C error count for the in-scope files (lib/lz4.c, lz4hc.c, lz4frame.c, xxhash.c).
# Usage: ./safe-c-count.sh [-v]   (-v prints each front-end error line)
# "front" is -mllvm -safe-c-ownership=false (bounds, null, types, casts); "all" adds
# the ownership rules, which appear only in a file whose other errors are gone.
# "warn" counts warnings with -w off, except -Wunused-unsafe: with ownership off, an
# __unsafe block needed only by the ownership rules looks unneeded (repros/03). Headers
# count once per .c file.
set -u
cd "$(dirname "$0")"
CC=${SAFEC_CC:?set SAFEC_CC to the bin/clang of a Safe C release package (safe-c-v0.5.3 or later)}
export SDKROOT=${SDKROOT:-$(xcrun --show-sdk-path)}
FILES="lib/lz4.c lib/lz4hc.c lib/lz4frame.c lib/xxhash.c"
FLAGS="-fsafe-c -fsyntax-only -ferror-limit=0 -w -Ilib"
tf=0; ta=0; tw=0
printf '%6s %6s %6s\n' front all warn
for f in $FILES; do
  out=$("$CC" $FLAGS -mllvm -safe-c-ownership=false "$f" 2>&1)
  nf=$(printf '%s\n' "$out" | grep -c ' error: ')
  [ "${1:-}" = -v ] && printf '%s\n' "$out" | grep ' error: '
  na=$("$CC" $FLAGS "$f" 2>&1 | grep -c ' error: ')
  nw=$("$CC" ${FLAGS/ -w / } -Wno-unused-unsafe -mllvm -safe-c-ownership=false "$f" 2>&1 | grep -c ' warning: ')
  printf '%6d %6d %6d %s\n' "$nf" "$na" "$nw" "$f"
  tf=$((tf + nf)); ta=$((ta + na)); tw=$((tw + nw))
done
printf '%6d %6d %6d total\n' "$tf" "$ta" "$tw"
