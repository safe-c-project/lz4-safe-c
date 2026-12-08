/* `__unsafe` that one checker mode requires and the other rejects, so no spelling
 * compiles clean in both modes.
 *
 *   clang -fsafe-c -fsyntax-only repros/03-unsafe-needed-by-one-mode-only.c
 *   clang -fsafe-c -fsyntax-only -mllvm -safe-c-ownership=false repros/03-unsafe-needed-by-one-mode-only.c
 *
 * (a) count_behind(): the parameter `__counted_by(*np)` (a count behind a pointer) needs
 *     the function to be `__unsafe` in both modes; with ownership on, the function is then
 *     rejected because "its body passes" the ownership checks. Expected: accepted, as the
 *     `__unsafe` is what the front end asks for (lz4's LZ4_compress_destSize API takes
 *     `int* srcSizePtr` as the count of `src`).
 * (b) bump(): moving an `_Unchecked` pointer needs `__unsafe { }` with ownership on;
 *     with ownership off the same block gets -Wunused-unsafe ("contains nothing Safe C
 *     would reject"). Expected: the warning knows the block is needed by ownership.
 *     (littlefs and lz4 pass -Wno-unused-unsafe for this.) */
#include <stddef.h>
typedef unsigned char BYTE;

__unsafe int count_behind(const char *__counted_by(*np) s, int *np)
{
    int n = *np;
    if (n > 0 && s[0] == 'a') n--;
    *np = n;
    return n;
}

struct S { const BYTE *_Unchecked _Nullable __unsafe_indexable d; size_t n; };

void bump(struct S *s, size_t k)
{
    __unsafe { s->d = s->d + k; }
}
