/* Speed of the lz4 block API: LZ4_compress_default, LZ4_compress_HC (level 9) and
 * LZ4_decompress_safe, in MB/s of uncompressed data, best of N runs.
 * Linked against plain and Safe C builds of lib/ by safe-c-gate.sh; this file is plain C.
 * Usage: bench FILE... (the files are concatenated) [-n RUNS] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "lz4.h"
#include "lz4hc.h"

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static char* readAll(int nfiles, char** files, size_t* size)
{
    size_t cap = 1 << 20, n = 0;
    char* buf = malloc(cap);
    for (int i = 0; i < nfiles; i++) {
        FILE* f = fopen(files[i], "rb");
        if (!f) { perror(files[i]); exit(2); }
        for (;;) {
            if (n == cap) { cap *= 2; buf = realloc(buf, cap); }
            size_t r = fread(buf + n, 1, cap - n, f);
            if (r == 0) break;
            n += r;
        }
        fclose(f);
    }
    *size = n;
    return buf;
}

int main(int argc, char** argv)
{
    int runs = 7, nfiles = 0;
    char* files[256];
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n") && i + 1 < argc) runs = atoi(argv[++i]);
        else if (nfiles < 256) files[nfiles++] = argv[i];
    }
    if (nfiles == 0) { fprintf(stderr, "usage: bench FILE... [-n RUNS]\n"); return 2; }
    size_t size;
    char* src = readAll(nfiles, files, &size);
    int const bound = LZ4_compressBound((int)size);
    char* comp = malloc((size_t)bound);
    char* hc = malloc((size_t)bound);
    char* out = malloc(size);
    double bc = 1e9, bh = 1e9, bd = 1e9;
    int csize = 0, hsize = 0;
    for (int r = 0; r < runs; r++) {
        double t = now();
        /* repeat each measured step enough to take ~0.1 s on this input size */
        int const reps = (int)(200000000 / (size + 1)) + 1;
        for (int k = 0; k < reps; k++) csize = LZ4_compress_default(src, comp, (int)size, bound);
        t = (now() - t) / reps; if (t < bc) bc = t;
        t = now();
        for (int k = 0; k < reps; k++) {
            if (LZ4_decompress_safe(comp, out, csize, (int)size) != (int)size) { fprintf(stderr, "decode failed\n"); return 1; }
        }
        t = (now() - t) / reps; if (t < bd) bd = t;
        if (r < 3) {   /* HC is slow: 3 runs */
            t = now();
            hsize = LZ4_compress_HC(src, hc, (int)size, bound, 9);
            t = now() - t; if (t < bh) bh = t;
        }
    }
    if (memcmp(src, out, size)) { fprintf(stderr, "round trip differs\n"); return 1; }
    double const mb = (double)size / 1e6;
    printf("input %zu bytes, fast %d, hc9 %d\n", size, csize, hsize);
    printf("compress %.1f MB/s\n", mb / bc);
    printf("hc9 %.1f MB/s\n", mb / bh);
    printf("decompress %.1f MB/s\n", mb / bd);
    return 0;
}
