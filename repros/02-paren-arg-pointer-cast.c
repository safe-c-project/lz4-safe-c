/* Ownership checker: parentheses around a call argument turn an accepted implicit
 * array-to-void* conversion into "a pointer cast has no ownership rule".
 *
 *   clang -fsafe-c -fsyntax-only repros/02-paren-arg-pointer-cast.c
 *
 * Expected: no error (f and g differ only by parentheses around the argument).
 * Actual (build.snap-lz4): error: a pointer cast has no ownership rule; ... (twice), at g.
 * -mllvm -safe-c-ownership=false: no error.
 * Hit in lz4.c through upstream's macro `#define LZ4_memset(p,v,s) memset((p),(v),(s))`;
 * lz4.c drops the parentheses in that macro under __SAFE_C__.
 * Probably the same family as 01-ownership-cast-arg-vs-local.c. */
#include <string.h>
typedef unsigned char BYTE;

BYTE f(void) { BYTE v[8]; memset(v, 0, 8); return v[1]; }     /* accepted */
BYTE g(void) { BYTE v[8]; memset((v), 0, 8); return v[1]; }   /* rejected */
