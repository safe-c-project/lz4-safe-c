/* Ownership checker treats the same pointer cast differently by position.
 * Command:
 *   SDKROOT=$(xcrun --show-sdk-path) ~/git/llvm-safe-c-fam/build.snap-lz4/bin/clang \
 *     -fsafe-c -fsyntax-only repros/01-ownership-cast-arg-vs-local.c
 * Expected: both functions get the same verdict (both accepted: the cast is between
 *   pointer-free types and only bytes are written; or both rejected).
 * Actual: in_arg() gets "a pointer cast has no ownership rule" (twice, same location);
 *   in_local() is accepted. lib/xxhash.c uses the in_local() form. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef unsigned char BYTE;
struct st { uint32_t memsize; uint32_t mem32[4]; };

void in_arg(struct st* s, const BYTE* __counted_by(n) p, size_t n)
{
    memcpy((BYTE*)s->mem32 + s->memsize, p, n);
}

void in_local(struct st* s, const BYTE* __counted_by(n) p, size_t n)
{
    BYTE* b = (BYTE*)s->mem32;
    memcpy(b + s->memsize, p, n);
}
