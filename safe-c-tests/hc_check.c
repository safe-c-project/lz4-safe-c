/* hc_check : prints size and FNV-1a of lz4hc outputs (one-shot, streaming in 64 KB blocks
 * with and without a loaded dictionary, double-buffered (external dictionary), attached
 * dictionary, destSize) for each file and level, and checks that each round-trips.
 * Build it against two lz4hc builds and diff the outputs.
 * Usage: hc_check FILE...        (the first file also serves as dictionary for the others)
 *        hc_check -bench FILE    (level 9 MB/s, best of 5, on FILE repeated to ~20 MB) */
#define LZ4_HC_STATIC_LINKING_ONLY
#include "lz4.h"
#include "lz4hc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BLOCK (64 * 1024)
static int g_fail = 0;

static unsigned long long fnv(const char* p, size_t n)
{
    unsigned long long h = 1469598103934665603ULL;
    size_t i;
    for (i = 0; i < n; i++) { h ^= (unsigned char)p[i]; h *= 1099511628211ULL; }
    return h;
}

static char* readFile(const char* path, size_t* size)
{
    FILE* f = fopen(path, "rb");
    char* buf;
    long n;
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    buf = (char*)malloc((size_t)n + 1);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { perror(path); exit(1); }
    fclose(f);
    *size = (size_t)n;
    return buf;
}

static void check(const char* what, const char* name, int level, int ok)
{
    if (!ok) { printf("FAIL %s %s level %d\n", what, name, level); g_fail = 1; }
}

/* blocks of the stream, concatenated in out, each preceded by its 4-byte size */
static void streamRun(const char* tag, const char* name, int level, const char* src, size_t n,
                      const char* dict, int dictSize, int attach, int doubleBuf)
{
    size_t const cap = (size_t)LZ4_compressBound(BLOCK) + 4;
    char* out = (char*)malloc((n / BLOCK + 1) * cap);
    char* dec = (char*)malloc(n + 1);
    char* ring = (char*)malloc(2 * BLOCK);
    LZ4_streamHC_t* s = LZ4_createStreamHC();
    LZ4_streamHC_t* d = LZ4_createStreamHC();
    LZ4_streamDecode_t sd;
    size_t pos = 0, o = 0, total = 0;
    int bi = 0;
    LZ4_resetStreamHC_fast(s, level);
    if (dict && !attach) LZ4_loadDictHC(s, dict, dictSize);
    if (dict && attach) {
        LZ4_resetStreamHC_fast(d, level);
        LZ4_loadDictHC(d, dict, dictSize);
        LZ4_attach_HC_dictionary(s, d);
    }
    while (pos < n) {
        /* attached dictionary : 512-byte blocks, below dictCopyMin, so that the dictionary is searched in place */
        int const blk = attach ? 512 : BLOCK;
        int const bs = (int)((n - pos) < (size_t)blk ? (n - pos) : (size_t)blk);
        const char* in = src + pos;
        int c;
        if (doubleBuf) { memcpy(ring + bi * BLOCK, in, (size_t)bs); in = ring + bi * BLOCK; bi ^= 1; }
        c = LZ4_compress_HC_continue(s, in, out + o + 4, bs, (int)cap - 4);
        check(tag, name, level, c > 0);
        memcpy(out + o, &c, 4);
        o += 4 + (size_t)c;
        pos += (size_t)bs;
    }
    total = o;
    /* round trip */
    LZ4_setStreamDecode(&sd, dict, dict ? dictSize : 0);
    pos = 0; o = 0;
    while (o < total) {
        int c, r;
        memcpy(&c, out + o, 4);
        r = LZ4_decompress_safe_continue(&sd, out + o + 4, dec + pos, c, (int)(n - pos));
        check(tag, name, level, r > 0);
        if (r <= 0) break;
        pos += (size_t)r; o += 4 + (size_t)c;
    }
    check(tag, name, level, pos == n && memcmp(dec, src, n) == 0);
    printf("%s %s L%d size %zu fnv %016llx\n", tag, name, level, total, fnv(out, total));
    LZ4_freeStreamHC(s); LZ4_freeStreamHC(d);
    free(out); free(dec); free(ring);
}

static void oneFile(const char* name, const char* src, size_t n, const char* dict, int dictSize)
{
    static const int levels[] = { 2, 3, 4, 9, 10, 11, 12 };
    size_t const cap = (size_t)LZ4_compressBound((int)n);
    char* dst = (char*)malloc(cap + 1);
    char* dec = (char*)malloc(n + 1);
    void* state = malloc((size_t)LZ4_sizeofStateHC());
    size_t li;
    for (li = 0; li < sizeof(levels) / sizeof(levels[0]); li++) {
        int const level = levels[li];
        int c, r, consumed;
        /* one-shot */
        c = LZ4_compress_HC(src, dst, (int)n, (int)cap, level);
        check("oneshot", name, level, c > 0);
        r = LZ4_decompress_safe(dst, dec, c, (int)n);
        check("oneshot", name, level, r == (int)n && memcmp(dec, src, n) == 0);
        printf("oneshot %s L%d size %d fnv %016llx\n", name, level, c, fnv(dst, (size_t)c));
        /* extState, limited output (dstCapacity < bound) */
        c = LZ4_compress_HC_extStateHC(state, src, dst, (int)n, (int)(n - n / 8), level);
        if (c > 0) {
            r = LZ4_decompress_safe(dst, dec, c, (int)n);
            check("extstate", name, level, r == (int)n && memcmp(dec, src, n) == 0);
        }
        printf("extstate %s L%d size %d fnv %016llx\n", name, level, c, c > 0 ? fnv(dst, (size_t)c) : 0ULL);
        /* destSize : half the input */
        consumed = (int)n;
        c = LZ4_compress_HC_destSize(state, src, dst, &consumed, (int)(n / 2), level);
        check("destsize", name, level, c > 0 && c <= (int)(n / 2));
        r = LZ4_decompress_safe(dst, dec, c, (int)n);
        check("destsize", name, level, r == consumed && memcmp(dec, src, (size_t)consumed) == 0);
        printf("destsize %s L%d consumed %d size %d fnv %016llx\n", name, level, consumed, c, fnv(dst, (size_t)c));
        /* streams */
        streamRun("stream", name, level, src, n, NULL, 0, 0, 0);
        streamRun("dict", name, level, src, n, dict, dictSize, 0, 0);
        streamRun("ring", name, level, src, n, NULL, 0, 0, 1);
        streamRun("attach", name, level, src, n, dict, dictSize, 1, 0);
        /* destSize to an eighth : stops before the end of input (fillOutput) */
        consumed = (int)n;
        c = LZ4_compress_HC_destSize(state, src, dst, &consumed, (int)(n / 8), level);
        check("destsize8", name, level, c > 0 && c <= (int)(n / 8));
        r = LZ4_decompress_safe(dst, dec, c, (int)n);
        check("destsize8", name, level, r == consumed && memcmp(dec, src, (size_t)consumed) == 0);
        printf("destsize8 %s L%d consumed %d size %d fnv %016llx\n", name, level, consumed, c, fnv(dst, (size_t)c));
    }
    free(dst); free(dec); free(state);
}

static int bench(const char* path)
{
    size_t n0, n = 0;
    char* one = readFile(path, &n0);
    size_t const target = 20u << 20;
    char* src = (char*)malloc(target + n0);
    char* dst;
    int cap, c = 0, i;
    double best = 1e30;
    while (n < target) { memcpy(src + n, one, n0); n += n0; }
    cap = LZ4_compressBound((int)n);
    dst = (char*)malloc((size_t)cap);
    for (i = 0; i < 5; i++) {
        struct timespec t0, t1;
        double dt;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        c = LZ4_compress_HC(src, dst, (int)n, cap, 9);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        dt = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) * 1e-9;
        if (dt < best) best = dt;
    }
    printf("level 9: %zu -> %d bytes, best of 5: %.1f MB/s\n", n, c, (double)n / best / 1e6);
    return 0;
}

int main(int argc, char** argv)
{
    size_t dictFileSize;
    char* dictFile;
    int dictSize, i;
    if (argc == 3 && strcmp(argv[1], "-bench") == 0) return bench(argv[2]);
    if (argc < 2) { fprintf(stderr, "usage: hc_check FILE... | -bench FILE\n"); return 2; }
    dictFile = readFile(argv[1], &dictFileSize);
    dictSize = (int)(dictFileSize < 32768 ? dictFileSize : 32768);
    for (i = 1; i < argc; i++) {
        size_t n;
        char* src = readFile(argv[i], &n);
        const char* base = strrchr(argv[i], '/');
        /* the dictionary : 32 KB of the first file (of the second, for the first) */
        const char* dict = dictFile;
        char* other = NULL;
        size_t on;
        if (i == 1 && argc > 2) { other = readFile(argv[2], &on); dict = other; dictSize = (int)(on < 32768 ? on : 32768); }
        oneFile(base ? base + 1 : argv[i], src, n, dict, dictSize);
        if (other) { free(other); dictSize = (int)(dictFileSize < 32768 ? dictFileSize : 32768); }
        free(src);
    }
    printf(g_fail ? "SOME CHECKS FAILED\n" : "all round trips ok\n");
    return g_fail;
}
