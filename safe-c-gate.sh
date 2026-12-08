#!/bin/bash
# Gate for the lz4 Safe C port: reruns every check in PORT.md and exits nonzero on any
# regression.
#   1. counts      front-end and warning counts are 0 in every in-scope file; ownership
#                  errors, __unsafe sites and unchecked lines are not above the recorded
#                  numbers; every __unsafe has a comment on the line above it
#   2. builds      up (v1.11.1), plain (this branch, Apple clang), safec (in-scope library
#                  files under -fsafe-c), via safe-c-build.sh; plain lib warning-free
#   3. tests       upstream fuzzer and frametest (seed 1) pass on all three
#   4. round trip  lz4 CLI, levels 1, 9, 12, every corpus file: safec's frames are
#                  byte-identical to up's, and each build decodes the other's
#   5. fuzz        3000 mutated frames + 3000 mutated blocks: no unchecked crash under
#                  safec, no ASan report on upstream + ASan
#   6. planted     two out-of-bounds bugs planted in the decoder: the plain build returns
#                  success with corrupted memory, the safec build traps
#   7. speed       block compress / HC 9 / decompress MB/s, plain vs safec at -O3: the
#                  ratio may not fall below the recorded floor
# Usage: ./safe-c-gate.sh [nfuzz=3000] [seed=1]
set -u
cd "$(dirname "$0")"
ROOT=$PWD
NFUZZ=${1:-3000}
SEED=${2:-1}
CC=/usr/bin/clang
SAFEC=${SAFEC_CC:?set SAFEC_CC to the bin/clang of a Safe C release package (safe-c-v0.5.3 or later)}
export SAFEC_CC=$SAFEC
export SDKROOT=${SDKROOT:-$(xcrun --show-sdk-path)}
SAFE="$SAFEC -fsafe-c -mllvm -safe-c-ownership=false -Wno-unused-unsafe"  # repros/03
B=$ROOT/safe-c-build
FILES="lib/lz4.c lib/lz4hc.c lib/lz4frame.c lib/xxhash.c"
SRC="lib/lz4.c lib/lz4.h lib/lz4hc.c lib/lz4hc.h lib/lz4frame.c lib/lz4frame.h lib/xxhash.c lib/xxhash.h"

# Recorded numbers (raise only with a reason in PORT.md).
MAX_ALL=${MAX_ALL:-68}       # ownership-on errors, all files
MAX_UNSAFE=${MAX_UNSAFE:-42}  # __unsafe sites, all in-scope files
MAX_UNCHECKED=${MAX_UNCHECKED:-144} # lines inside __unsafe
MIN_COMPRESS=${MIN_COMPRESS:-0.85}
MIN_HC=${MIN_HC:-0.65}
MIN_DECOMPRESS=${MIN_DECOMPRESS:-0.52}

fail=0
note() { printf '%s\n' "$*"; }
bad() { printf 'FAIL: %s\n' "$*"; fail=1; }
mkdir -p "$B"

# 1. counts
out=$(./safe-c-count.sh)
note "$out"
read -r tf ta tw _ <<<"$(printf '%s\n' "$out" | tail -1)"
[ "$tf" -eq 0 ] || bad "front-end errors: $tf"
[ "$tw" -eq 0 ] || bad "warnings: $tw"
[ "$ta" -le "$MAX_ALL" ] || bad "ownership errors $ta > $MAX_ALL"
# __unsafe sites (blocks and functions; not __unsafe_indexable / __unsafe_forge_*)
unsafe=$(grep -nE '__unsafe([^_a-zA-Z]|$)' $SRC | grep -v '#define\|#  define' | grep -v '^[^:]*:[0-9]*: *\(/\*\|\*\|//\)' )
nunsafe=$(printf '%s\n' "$unsafe" | grep -c .)
[ "$nunsafe" -le "$MAX_UNSAFE" ] || bad "__unsafe sites $nunsafe > $MAX_UNSAFE"
# each needs a comment: on the line above, or on its own line
while IFS=: read -r f l rest; do
  [ -n "$f" ] || continue
  prev=$(sed -n "$((l - 1))p" "$f")
  if ! printf '%s\n%s\n' "$prev" "$rest" | grep -q '/\*\|//\|\*/'; then bad "__unsafe without a reason: $f:$l"; fi
done <<<"$unsafe"
# lines inside __unsafe: a block counts to its closing brace; a function to the end of its body
unchecked=$(awk '
  FNR == 1 { depth = 0; inside = 0 }
  {
    line = $0
    if (!inside && line ~ /__unsafe([^_a-zA-Z]|$)/ && line !~ /^[ \t]*(\/\*|\*|\/\/)/) { inside = 1; depth = 0; started = 0 }
    if (inside) {
      n++
      o = gsub(/\{/, "{", line); c = gsub(/\}/, "}", line)
      depth += o - c; if (o > 0) started = 1
      if (started && depth <= 0) inside = 0
    }
  }
  END { print n + 0 }' $SRC)
total=$(cat $SRC | grep -v '^[[:space:]]*$' | grep -cv '^[[:space:]]*\(/\*\|\*\|//\)')
pct=$(awk -v u="$unchecked" -v t="$total" 'BEGIN { printf "%.2f", 100 * (1 - u / t) }')
[ "$unchecked" -le "$MAX_UNCHECKED" ] || bad "lines in __unsafe $unchecked > $MAX_UNCHECKED"
note "unsafe sites: $nunsafe, lines in __unsafe: $unchecked of $total code lines ($pct% checked)"

# 2. builds
./safe-c-build.sh up plain safec || bad "build"
grep -h 'warning:' "$B"/plain/obj/{lz4,lz4hc,lz4frame,xxhash}.log 2>/dev/null | head -5 | grep . && bad "plain lib has warnings"
grep -h 'warning:\|error:' "$B"/safec/obj/{lz4,lz4hc,lz4frame,xxhash}.log 2>/dev/null | head -5 | grep . && bad "safec lib has warnings"

# 3. upstream tests
for v in up plain safec; do
  ( "$B/$v/fuzzer" -s"$SEED" -i300 >"$B/fuzzer-$v.log" 2>&1; echo $? >"$B/fuzzer-$v.rc" ) &
  ( "$B/$v/frametest" -s"$SEED" -i300 >"$B/frametest-$v.log" 2>&1; echo $? >"$B/frametest-$v.rc" ) &
done
wait
for v in up plain safec; do
  for t in fuzzer frametest; do
    if [ "$(cat "$B/$t-$v.rc")" = 0 ]; then note "$t $v: pass"
    else tail -3 "$B/$t-$v.log"; bad "$t $v (see $B/$t-$v.log)"; fi
  done
done

# 4. round trip: corpus = this tree's sources + /usr/share/dict/words
C=$B/rt; rm -rf "$C"; mkdir -p "$C"
corpus="$(ls "$ROOT"/lib/*.[ch] "$ROOT"/programs/*.[ch]) /usr/share/dict/words"
nrt=0; nrt_ok=0
for lvl in 1 9 12; do
  for f in $corpus; do
    nrt=$((nrt + 1))
    "$B/up/lz4" -q -$lvl -c "$f" >"$C/up.lz4" 2>/dev/null
    "$B/safec/lz4" -q -$lvl -c "$f" >"$C/safec.lz4" 2>/dev/null
    if cmp -s "$C/up.lz4" "$C/safec.lz4" &&
       "$B/safec/lz4" -q -dc "$C/up.lz4" 2>/dev/null | cmp -s - "$f" &&
       "$B/up/lz4" -q -dc "$C/safec.lz4" 2>/dev/null | cmp -s - "$f"; then
      nrt_ok=$((nrt_ok + 1))
    else bad "round trip -$lvl $f"; fi
  done
done
note "round trip: $nrt_ok / $nrt identical (levels 1, 9, 12)"

# 5. mutation fuzz (asserts off, as shipped)
F=$B/fuzz; mkdir -p "$F"
FL="-O2 -g -DNDEBUG -DXXH_NAMESPACE=LZ4_ -I$ROOT/lib"
fuzzbuild() { # name cc flags srcdir
  local o=$F/$1; mkdir -p "$o"
  for f in lz4 lz4hc lz4frame xxhash; do $2 $3 $FL -c "$4/lib/$f.c" -o "$o/$f.o" || return 1; done
  $CC ${3/-fsafe-c -mllvm -safe-c-ownership=false -Wno-unused-unsafe/} $FL -w -c safe-c-tests/fuzz.c -o "$o/fuzz.o" &&
  $CC ${3/-fsafe-c -mllvm -safe-c-ownership=false -Wno-unused-unsafe/} "$o"/*.o -o "$o/fuzz"
}
fuzzbuild asan "$CC" "-fsanitize=address" "$B/upstream-src" || bad "fuzz build asan"
fuzzbuild safec "$SAFE" "" "$ROOT" || bad "fuzz build safec"
seeds="lib/lz4.c /bin/zsh /usr/share/dict/words README.md"
for v in asan safec; do
  ASAN_OPTIONS=exitcode=99:detect_leaks=0 "$F/$v/fuzz" "$((NFUZZ * 2))" "$SEED" $seeds >"$F/$v.txt" 2>"$F/$v.err" &
done
wait
for v in asan safec; do note "fuzz $v: $(cat "$F/$v.txt")"; done
grep -q ' crash 0$' "$F/safec.txt" || bad "fuzz: unchecked crash under safec"
grep -q ' asan 0 crash 0$' "$F/asan.txt" || bad "fuzz: upstream + ASan reported a memory error"

# 6. planted bugs
P=$B/plant; rm -rf "$P"; mkdir -p "$P"
$CC -O1 -I"$ROOT/lib" -c safe-c-tests/plant_test.c -o "$P/plant_test.o"
for n in 1 2; do
  mkdir -p "$P/$n"
  perl -0e 'local $/; open F, $ARGV[0]; $s = <F>; open R, $ARGV[1]; $r = <R>; open S, $ARGV[2]; $t = <S>;
    my $c = ($t =~ s/\Q$s\E/$r/); die "plant '"$n"': find text not found\n" unless $c; print $t' \
    "safe-c-tests/plant/$n.find" "safe-c-tests/plant/$n.replace" lib/lz4.c >"$P/$n/lz4.c" || { bad "plant $n"; continue; }
  cp lib/*.h "$P/$n/"
  $CC -O1 -I"$P/$n" -c "$P/$n/lz4.c" -o "$P/$n/plain.o" && $CC "$P/plant_test.o" "$P/$n/plain.o" -o "$P/$n/plain"
  $SAFE -O1 -I"$P/$n" -c "$P/$n/lz4.c" -o "$P/$n/safec.o" && $CC "$P/plant_test.o" "$P/$n/safec.o" -o "$P/$n/safec"
  $CC -O1 -I"$ROOT/lib" -c lib/lz4.c -o "$P/$n/clean.o" && $CC "$P/plant_test.o" "$P/$n/clean.o" -o "$P/$n/clean"
  rc=$("$P/$n/clean" $n >"$P/$n/clean.txt" 2>&1; echo $?)
  rp=$("$P/$n/plain" $n >"$P/$n/plain.txt" 2>&1; echo $?)
  rs=$("$P/$n/safec" $n >"$P/$n/safec.txt" 2>&1; echo $?)
  note "planted $n: unplanted: $(cat "$P/$n/clean.txt"); plain: $(cat "$P/$n/plain.txt") (exit $rp); safec: exit $rs"
  grep -q 'returned -' "$P/$n/clean.txt" || bad "planted $n: the unplanted decoder does not reject the input"
  grep -q 'corrupted\|overwritten' "$P/$n/plain.txt" || bad "planted $n: the plain build did not show the bug"
  # 133 = 128 + SIGTRAP
  [ "$rs" = 133 ] || bad "planted $n: the safec build did not trap (exit $rs)"
done

# 7. speed
S=$B/speed; mkdir -p "$S"
cat lib/*.c lib/*.h /usr/share/dict/words >"$S/corpus.bin"
for f in lz4 lz4hc; do
  $CC -O3 -DNDEBUG -I"$ROOT/lib" -c lib/$f.c -o "$S/$f-plain.o" &
  $SAFE -O3 -DNDEBUG -I"$ROOT/lib" -c lib/$f.c -o "$S/$f-safec.o" &
done
$CC -O3 -I"$ROOT/lib" -c safe-c-tests/bench.c -o "$S/bench.o" &
wait
$CC "$S/bench.o" "$S/lz4-plain.o" "$S/lz4hc-plain.o" -o "$S/bench-plain"
$CC "$S/bench.o" "$S/lz4-safec.o" "$S/lz4hc-safec.o" -o "$S/bench-safec"
# interleaved runs, best of each
: >"$S/plain.txt"; : >"$S/safec.txt"
for r in 1 2 3; do
  "$S/bench-plain" "$S/corpus.bin" -n 3 >>"$S/plain.txt"
  "$S/bench-safec" "$S/corpus.bin" -n 3 >>"$S/safec.txt"
done
best() { grep "^$2 " "$1" | awk '{ if ($2 > m) m = $2 } END { print m }'; }
for k in compress hc9 decompress; do
  p=$(best "$S/plain.txt" $k); s=$(best "$S/safec.txt" $k)
  ratio=$(awk -v p="$p" -v s="$s" 'BEGIN { printf "%.2f", s / p }')
  note "speed $k: plain $p MB/s, safec $s MB/s, ratio $ratio"
  case $k in compress) min=$MIN_COMPRESS;; hc9) min=$MIN_HC;; decompress) min=$MIN_DECOMPRESS;; esac
  awk -v r="$ratio" -v m="$min" 'BEGIN { exit !(r >= m) }' || bad "speed $k ratio $ratio < $min"
done

if [ $fail -eq 0 ]; then note "GATE PASS"; else note "GATE FAIL"; fi
exit $fail
