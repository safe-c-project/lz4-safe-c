/* Mutation fuzz of the lz4 decoders: LZ4F_decompress (frames) and LZ4_decompress_safe
 * (blocks). Plain C, linked against plain, ASan and Safe C builds of lib/ by
 * safe-c-gate.sh. Seeds are compressed in-process (levels 1 and 9, frames with and
 * without checksums, linked and independent blocks); each mutant replaces 1 to 4 random
 * bytes, and a third are also cut short. Every mutant is decoded in a forked child so a
 * trap or crash is counted, not fatal.
 * Usage: fuzz N SEED FILE...   prints one line of counts:
 *   decoded  lz4 error  trap (SIGTRAP: a Safe C check)  asan (exit 99)  crash (any other signal) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include "lz4.h"
#include "lz4hc.h"
#include "lz4frame.h"

#define MAXSEEDS 64
typedef struct { unsigned char* p; size_t n; size_t orig; int frame; } seed_t;
static seed_t seeds[MAXSEEDS];
static int nseeds;
static unsigned long long rng;

static unsigned rnd(void)
{
    rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)(rng >> 33);
}

static unsigned char* readFile(const char* name, size_t max, size_t* n)
{
    FILE* f = fopen(name, "rb");
    unsigned char* b = malloc(max);
    if (!f) { perror(name); exit(2); }
    *n = fread(b, 1, max, f);
    fclose(f);
    return b;
}

static void addSeeds(const unsigned char* src, size_t n)
{
    static const int levels[2] = { 1, 9 };
    for (int l = 0; l < 2; l++) {
        /* a block */
        int const bound = LZ4_compressBound((int)n);
        unsigned char* c = malloc((size_t)bound);
        int const cs = levels[l] == 1 ? LZ4_compress_default((const char*)src, (char*)c, (int)n, bound)
                                      : LZ4_compress_HC((const char*)src, (char*)c, (int)n, bound, levels[l]);
        seeds[nseeds++] = (seed_t){ c, (size_t)cs, n, 0 };
        /* frames: content checksum on/off, block checksum, linked/independent, 64 KB blocks */
        for (int v = 0; v < 3; v++) {
            LZ4F_preferences_t prefs;
            memset(&prefs, 0, sizeof(prefs));
            prefs.compressionLevel = levels[l];
            prefs.frameInfo.blockSizeID = LZ4F_max64KB;
            prefs.frameInfo.contentChecksumFlag = v == 1 ? LZ4F_contentChecksumEnabled : LZ4F_noContentChecksum;
            prefs.frameInfo.blockChecksumFlag = v == 2 ? LZ4F_blockChecksumEnabled : LZ4F_noBlockChecksum;
            prefs.frameInfo.blockMode = v == 2 ? LZ4F_blockIndependent : LZ4F_blockLinked;
            size_t const fb = LZ4F_compressFrameBound(n, &prefs);
            unsigned char* f = malloc(fb);
            size_t const fs = LZ4F_compressFrame(f, fb, src, n, &prefs);
            if (LZ4F_isError(fs)) { fprintf(stderr, "seed frame: %s\n", LZ4F_getErrorName(fs)); exit(2); }
            seeds[nseeds++] = (seed_t){ f, fs, n, 1 };
        }
    }
}

/* returns 0 decoded, 1 lz4 error */
static int decode(const seed_t* s, const unsigned char* in, size_t n)
{
    if (!s->frame) {
        char* out = malloc(s->orig ? s->orig : 1);
        int const r = LZ4_decompress_safe((const char*)in, out, (int)n, (int)s->orig);
        free(out);
        return r < 0;
    } else {
        LZ4F_dctx* d;
        size_t const cap = 1 << 20;
        unsigned char* out = malloc(cap);
        size_t pos = 0, ret = 1;
        if (LZ4F_isError(LZ4F_createDecompressionContext(&d, LZ4F_VERSION))) exit(3);
        while (pos < n && ret != 0) {
            size_t dsz = cap, ssz = n - pos;
            ret = LZ4F_decompress(d, out, &dsz, in + pos, &ssz, NULL);
            if (LZ4F_isError(ret)) break;
            pos += ssz;
            if (ssz == 0 && dsz == 0) break;
        }
        LZ4F_freeDecompressionContext(d);
        free(out);
        return LZ4F_isError(ret) || ret != 0;
    }
}

int main(int argc, char** argv)
{
    if (argc < 4) { fprintf(stderr, "usage: fuzz N SEED FILE...\n"); return 2; }
    int const N = atoi(argv[1]);
    rng = strtoull(argv[2], NULL, 10) * 2654435761ULL + 1;
    for (int i = 3; i < argc && nseeds + 8 <= MAXSEEDS; i++) {
        size_t n;
        unsigned char* b = readFile(argv[i], 64 << 10, &n);
        addSeeds(b, n);
        free(b);
    }
    int counts[5] = { 0, 0, 0, 0, 0 };   /* decoded, error, trap, asan, crash */
    for (int i = 0; i < N; i++) {
        /* alternate frames and blocks */
        const seed_t* s;
        do { s = &seeds[rnd() % (unsigned)nseeds]; } while (s->frame != (i & 1));
        unsigned char* m = malloc(s->n);
        size_t n = s->n;
        memcpy(m, s->p, n);
        int const k = 1 + (int)(rnd() % 4);
        for (int j = 0; j < k; j++) m[rnd() % n] = (unsigned char)rnd();
        if (rnd() % 3 == 0) n = rnd() % n;
        fflush(stdout);
        pid_t const pid = fork();
        if (pid == 0) _exit(decode(s, m, n));
        int st;
        waitpid(pid, &st, 0);
        if (WIFEXITED(st)) {
            int const c = WEXITSTATUS(st);
            counts[c == 0 ? 0 : c == 1 ? 1 : c == 99 ? 3 : 4]++;
        } else if (WIFSIGNALED(st) && (WTERMSIG(st) == SIGTRAP || WTERMSIG(st) == SIGILL)) {
            counts[2]++;
        } else {
            counts[4]++;
            fprintf(stderr, "mutant %d: signal %d\n", i, WIFSIGNALED(st) ? WTERMSIG(st) : -1);
        }
        free(m);
    }
    printf("mutants %d seeds %d decoded %d error %d trap %d asan %d crash %d\n",
           N, nseeds, counts[0], counts[1], counts[2], counts[3], counts[4]);
    return 0;
}
