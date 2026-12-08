# lz4 under Safe C

Branch `safe-c` of lz4 v1.11.1 (aa4647fa) ports `lib/lz4.c`, `lib/lz4hc.c`,
`lib/lz4frame.c` and `lib/xxhash.c`, with their headers, to Safe C. `lib/lz4file.c` and
`programs/` are not in scope; they stay plain C and call the ported library.

**Status:** every in-scope file compiles under `-fsafe-c` with 0 front-end errors and 0
warnings. Upstream's fuzzer and frametest pass on the Safe C build. The CLI's frames are
byte-identical to upstream's at levels 1, 9 and 12. 6,000 mutated frames and blocks
cause no unchecked crash, and both planted out-of-bounds bugs trap. The run-time checks
stay on everywhere, cores included: no `_No_bounds_checks`, no pragmas, no legacy
headers. Two things are not done. With ownership on, 68 errors are left (below), and
the decoder runs at 0.57x of plain clang.

Compiler: a Safe C release package, safe-c-v0.5.3 or later (`SAFEC_CC=<package>/bin/clang ./safe-c-gate.sh`). Repros 01 and 02 are fixed in safe-c PR #173.

## Gates

`./safe-c-gate.sh [nfuzz=3000] [seed=1]` reruns everything below. It exits nonzero if any
count goes above the recorded value or any check fails. The recorded values are
`MAX_ALL`, `MAX_UNSAFE`, `MAX_UNCHECKED` and the `MIN_*` speed floors at the top of the
script. Results at the last commit:

| Gate | Result |
|---|---|
| Front-end errors (`-mllvm -safe-c-ownership=false`) | **0** (lz4.c 0, lz4hc.c 0, lz4frame.c 0, xxhash.c 0); 951 at v1.11.1 |
| Warnings (`-Wbounds-safety-*` and the rest, except `-Wunused-unsafe`, see repros/03) | **0** |
| Ownership-on errors | **68** (lz4.c 25, lz4hc.c 9, lz4frame.c 34, xxhash.c 0) |
| `__unsafe` sites (blocks and functions), each with a reason above it | **42** (lz4.c 21, lz4hc.c 10, lz4frame.c 10, xxhash.c 1) |
| Lines checked | **98.32%** (144 of 8,597 code lines are inside `__unsafe`) |
| Plain clang `-Wall -Wextra -Wcast-qual -Wundef -Wshadow -Wstrict-prototypes -Wpointer-arith` | no warnings |
| Upstream `fuzzer -s1 -i300` and `frametest -s1 -i300` (asserts on, `LZ4_DEBUG=1`) | pass on upstream, plain and Safe C builds |
| CLI round trip, 28 files (lib/, programs/, `/usr/share/dict/words`) x levels 1, 9, 12 | **84 / 84**: Safe C frames `cmp`-identical to upstream's, and each build decodes the other's |
| Mutation fuzz, 3,000 frames + 3,000 blocks (seed 1) | upstream+ASan: 1,377 decoded, 4,623 errors, 0 ASan reports. Safe C: the same counts, **0 traps, 0 unchecked crashes** |
| Planted bug 1: match offset check off by one (`safe-c-tests/plant/1.*`) | plain: returns 24, reads 1 byte before `dst`, output silently wrong. **Safe C: traps** in `LZ4_copyMatchExact` |
| Planted bug 2: last-literals end check off by one (`safe-c-tests/plant/2.*`) | plain: returns 5, writes 1 byte past `dst` (heap overwritten). **Safe C: traps** in `LZ4_decompress_generic` |
| Speed, block compress (`LZ4_compress_default`) | plain 637 MB/s, Safe C 580 MB/s: **0.91x** |
| Speed, HC level 9 | plain 37.6 MB/s, Safe C 26.9 MB/s: **0.72x** |
| Speed, block decompress (`LZ4_decompress_safe`) | plain 4,681 MB/s, Safe C 2,681 MB/s: **0.57x** |

Speed is measured by `safe-c-tests/bench.c` with `-O3 -DNDEBUG`, on a 3.1 MB corpus
(`lib/*` plus `/usr/share/dict/words`) on Apple M-series. Runs are interleaved and the
best of 9 is kept. Both builds use Apple clang except for the Safe C files.

Other agents' checks while porting, not in the gate:

- `safe-c-tests/xxh_check.c`: 476,774 XXH32/XXH64 lines, identical across upstream, plain
  and Safe C, both one-shot and streaming. XXH32 runs at the same speed.
- `safe-c-tests/hc_check.c`: lz4hc levels 2 to 12, block, streaming, extDict,
  attached-dictionary and destSize outputs, 393 lines identical to v1.11.1.
- frametest `-s7 -i6000`.
- CLI with `-BD`, `-BX`, `-B4..7`, `--content-size`, `--no-frame-crc` and `-T2/-T4`.

## Scripts

| Script | What |
|---|---|
| `safe-c-count.sh [-v]` | front / all / warn per file |
| `safe-c-build.sh [up plain safec asan]` | builds fuzzer, frametest, fullbench, datagen and the `lz4` CLI per variant into `safe-c-build/`. `up` is a worktree of v1.11.1. `safec` compiles the in-scope library files with `-fsafe-c` and everything else plain (plain code may call Safe C code) |
| `safe-c-gate.sh` | all of the above, plus the fuzz, planted-bug and speed runs |

## Design

| Where | What |
|---|---|
| `lib/safec.h` | copy of `safe-c-std/safec.h`. Annotations are empty for other compilers |
| `LZ4_NULLABLE`, `LZ4F_NULLABLE`, `XXH_*` | `_Nullable` etc. only under `__SAFE_C__`, so plain clang does not ask every other pointer for nullability (`-Wnullability-completeness`) |
| public headers | every `(ptr, size)` pair is `__counted_by` / `__sized_by`, and so are `*srcSizePtr` counts. Names, parameter types and public layouts are unchanged on 64-bit |
| `LZ4_stream_u`, `LZ4_streamDecode_u`, `LZ4_streamHC_u` | lost their `char minStateSize[]` member. A union of bytes and a struct holding pointers is rejected, because writing the bytes could forge the pointers. The sizes stay equal on 64-bit (static asserts). On 32-bit the structs are smaller than `*_MINSIZE` |
| stream history | fields that keep borrows across calls are `_Unchecked __unsafe_indexable`. Once per call they become bounded pointers in an `__unsafe { }` block, from the sizes the stream records (the streaming API requires the history to stay in place) |
| internal helpers | take `BYTE* __bidi_indexable`, not `void*`. `LZ4_noHistory` (a 1-byte static) stands for "no dictionary" instead of NULL |
| `LZ4_memcpy` | is `__builtin_memmove` under Safe C. Safe C checks memcpy for overlap at run time, while memmove needs no such check, and for these fixed sizes it is the same load and store. Bounds are checked either way. This took decompression from 0.43x to 0.57x |
| deprecated API | `LZ4_decompress_fast*`, `LZ4_compress`, `LZ4_uncompress`, `withPrefix64k` and the rest are kept, because upstream's tests use them. Buffers without a size get bounds from their contract (`LZ4_compressBound(n)` for a `dst`, a well-formed block of `originalSize` for a `_fast` source, the 64 KB before `dest`). The decoders behind them are checked against those bounds |
| lz4hc workspace | under Safe C the v1.11 trailing workspace (`hasWorkspace`, `LZ4_STREAMHC_EXTSIZE`) is never used. A `LZ4_streamHC_t*` cannot reach past itself, and a copied state carries the flag without the buffer. Levels 10 to 12 allocate their own buffer. Output is identical |
| lz4frame | `LZ4F_HEAPMODE` defaults to 1 under Safe C: stack mode stored a local's address in the cctx. `tmpIn`, `tmpOut` and `pending` are offsets, and job buffers are indices. `LZ4F_MULTITHREAD=1` is not ported: it compiles plain, but under Safe C it needs the pool's arrays as owned counted fields, the locks through `_Guarded_by`, and jobs passed as `_Send` owners |
| `read_variable_length`, `read_long_length_no_check` | return the bytes read through a `size_t*`, because a `const BYTE**` parameter has no ownership rule |

## `__unsafe` sites (42)

Each has a one-line reason in a comment above it or on the same line. By kind:

- **Stream history made bounded** (lz4.c 13, lz4hc.c 3, lz4frame.c 2: `LZ4F_mt_jobSrc`, `LZ4F_dictView`). The streaming API requires earlier blocks, dictionaries and attached streams to stay in place. The stream records their sizes, and two adjacent buffers are joined only after `prefixEnd == dest` is checked.
- **Caller `void*` state cast to the state struct** (lz4.c 2, lz4hc.c 2). Each comes after the size and alignment checks, and the state's pointers are reset before use.
- **Contract bounds for unsized deprecated parameters** (lz4.c 2, lz4hc.c 2).
- **Address-only reads of unchecked pointers** (lz4.c 1, lz4hc.c 1).
- **Function-level `__unsafe` for a count behind a pointer** (`__counted_by(*srcSizePtr)`): lz4.c 3 (destSize), lz4hc.c 2 (destSize), lz4frame.c 3 (getFrameInfo, decompress, decompress_usingDict). Each body is a few lines: it reads the count once, calls a checked `_internal()` function, and writes the count back.
- **Allocator and byte views** (lz4frame.c 5: `LZ4F_malloc`, `LZ4F_calloc`, `LZ4F_free`, `LZ4F_bytes`, `LZ4F_cbytes`; xxhash.c 1: `XXH_bytes`). Custom allocator results become bounded bytes, and a caller's `void*` buffer is viewed as bytes once, at the API boundary.

## Ownership (68 left)

- **lz4.c (25).** Most are pointer casts inside the `__unsafe { }` forging blocks: a block lifts every rule except ownership. The compiler suggests small `__unsafe` functions instead, but a forge helper callable from any safe code would hide the trust from its call sites, so the blocks stay. The rest:
  - `LZ4_compress_generic_validated` gets two arguments that reach one owner;
  - the three destSize functions are rejected for being `__unsafe` while their bodies pass ownership (repros/03);
  - one `uptrval` to pointer conversion.
- **lz4hc.c (9).** All come from `LZ4HC_encodeSequence` and its two siblings taking `const BYTE** ip/op/anchor`. The fix is a `_View` cursor struct, whose speed is not measured.
- **lz4frame.c (34).**
  - 8 come from the public API: `LZ4F_CustomMem` passed by value, its `opaqueState` borrow, the global default CMem, and the `LZ4F_cctx**` out parameters.
  - 17 are internal by-value `LZ4F_CustomMem` parameters, mechanical to change.
  - 3 are pointer-to-pointer parameters.
  - 6 are borrows kept in fields (cdict, typed state views, prefs, a job's back pointer).

## Upstream bug found

`LZ4F_moveDictBeforeTmpOut` (lz4frame.c) computes `dict + dictSize - tmpOutStart` even
when it copies nothing and `tmpOutStart > dictSize`, which makes a pointer before the
buffer (undefined behaviour in C). Safe C trapped on the 0-byte copy under
`frametest -s1`. The port computes the pointer only when it copies something. Worth
reporting upstream.

## Compiler repros (`repros/`)

| File | What |
|---|---|
| `01-ownership-cast-arg-vs-local.c` | with ownership on, `memcpy((BYTE*)s->mem32 + off, ...)` is rejected ("a pointer cast has no ownership rule"), but the same cast stored in a local first is accepted: one of the two is wrong |
| `02-paren-arg-pointer-cast.c` | `memset((v), 0, 8)` is rejected with ownership on, while `memset(v, 0, 8)` is accepted: parentheses change the verdict. lz4.c drops upstream's parentheses in `LZ4_memset`/`MEM_INIT` under Safe C |
| `03-unsafe-needed-by-one-mode-only.c` | (a) a function must be `__unsafe` for a `__counted_by(*np)` parameter, and with ownership on it is then rejected for "its body passes" the ownership checks. (b) an `__unsafe { }` block that ownership needs gets `-Wunused-unsafe` with ownership off. No spelling is clean in both modes. The scripts pass `-Wno-unused-unsafe` (as littlefs does) |

## Earlier port

[safe-c-notes/ports/lz4](https://github.com/safe-c-project/safe-c/tree/main/safe-c-notes/ports/lz4) in the Safe C repo ported lz4.c from dev 94171b0. This port
started from that code merged onto v1.11.1, with these changes:

- its `LZ4_AUDITED` (`__unsafe _No_bounds_checks` on the cores) is removed, so all checks are back on;
- the APIs it deleted are restored with bounds;
- `incomplete_input`, which v1.11.1 does not have, is removed.
