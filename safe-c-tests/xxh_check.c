/* Differential check for lib/xxhash.c: prints XXH32/XXH64 hashes (one-shot and
 * streaming with random split points) so a plain build and a -fsafe-c build of
 * xxhash.c can be compared line by line. `xxh_check bench` prints MB/s instead.
 * Build: cc -O2 -Ilib safe-c-tests/xxh_check.c xxhash.o */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "xxhash.h"

static unsigned long long rng = 0x2545F4914F6CDD1DULL;
static size_t rnd(size_t n)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return n ? (size_t)(rng % n) : 0;
}

/* Streams buf in random-sized pieces (including empty ones). */
static void stream(const unsigned char* buf, size_t len, unsigned long long seed,
                   unsigned* h32, unsigned long long* h64)
{
    XXH32_state_t* s32 = XXH32_createState();
    XXH64_state_t* s64 = XXH64_createState();
    size_t pos = 0;
    XXH32_reset(s32, (unsigned)seed);
    XXH64_reset(s64, seed);
    while (pos < len) {
        size_t n = rnd(len - pos + 1);
        if (rnd(4) == 0) n = rnd(40);
        if (n > len - pos) n = len - pos;
        XXH32_update(s32, buf + pos, n);
        XXH64_update(s64, buf + pos, n);
        pos += n;
    }
    *h32 = XXH32_digest(s32);
    *h64 = XXH64_digest(s64);
    XXH32_freeState(s32);
    XXH64_freeState(s64);
}

static void line(const char* tag, size_t i, const unsigned char* buf, size_t len,
                 unsigned long long seed)
{
    unsigned s32; unsigned long long s64;
    unsigned o32 = XXH32(buf, len, (unsigned)seed);
    unsigned long long o64 = XXH64(buf, len, seed);
    stream(buf, len, seed, &s32, &s64);
    printf("%s %zu %zu %llx %08x %016llx %08x %016llx\n", tag, i, len, seed, o32, o64, s32, s64);
}

static unsigned char* readFile(const char* path, size_t* len)
{
    FILE* f = fopen(path, "rb");
    unsigned char* b;
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END); *len = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    b = malloc(*len + 1);
    if (!b || fread(b, 1, *len, f) != *len) { perror("read"); exit(1); }
    fclose(f);
    return b;
}

static double now(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static void bench(void)
{
    size_t const n = 100u << 20;
    unsigned char* b = malloc(n);
    unsigned acc32 = 0; unsigned long long acc64 = 0;
    double best32 = 1e9, best64 = 1e9;
    size_t i; int r;
    for (i = 0; i < n; i++) b[i] = (unsigned char)rnd(256);
    for (r = 0; r < 5; r++) {
        double t = now(); acc32 += XXH32(b, n, (unsigned)r); t = now() - t;
        if (t < best32) best32 = t;
        t = now(); acc64 += XXH64(b, n, (unsigned)r); t = now() - t;
        if (t < best64) best64 = t;
    }
    printf("XXH32 %.0f MB/s  XXH64 %.0f MB/s  (%x %llx)\n",
           n / 1e6 / best32, n / 1e6 / best64, acc32, acc64);
    free(b);
}

int main(int argc, char** argv)
{
    static const unsigned long long seeds[2] = { 0, 0x9E3779B1 };
    unsigned char pat[300 + 8];
    unsigned char* words; size_t wlen, i, start, k;
    int si;
    if (argc > 1 && !strcmp(argv[1], "bench")) { bench(); return 0; }
    for (i = 0; i < sizeof(pat); i++) pat[i] = (unsigned char)(i * 131 + 7);
    words = readFile("/usr/share/dict/words", &wlen);
    for (si = 0; si < 2; si++) {
        unsigned long long seed = seeds[si];
        printf("null %llx %08x %016llx\n", seed, XXH32(NULL, 0, (unsigned)seed), XXH64(NULL, 0, seed));
        for (k = 0; k < 8; k++)   /* every alignment of the start */
            for (i = 0; i <= 300; i++) line("pat", k, pat + k, i, seed);
        line("dict", 0, words, wlen, seed);
        for (start = 0, k = 0, i = 0; i <= wlen; i++) {
            if (i == wlen || words[i] == '\n') {
                line("word", k++, words + start, i - start, seed);
                start = i + 1;
            }
        }
    }
    free(words);
    return 0;
}
