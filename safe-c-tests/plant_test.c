/* Inputs for the planted decoder bugs (safe-c-tests/plant/). Plain C, linked against a
 * plain or a Safe C build of lib/lz4.c by safe-c-gate.sh.
 *   plant_test 1 : a match whose offset reaches one byte before dst (the decoder must
 *                  return an error; planted bug 1 lets it read dst[-1])
 *   plant_test 2 : last literals one byte longer than dst (the decoder must return an
 *                  error; planted bug 2 lets it write dst[cap])
 * Prints what the decoder returned and whether the output or the bytes around dst were
 * corrupted. A Safe C build traps instead (the process dies by SIGTRAP). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lz4.h"

int main(int argc, char** argv)
{
    int const which = argc > 1 ? atoi(argv[1]) : 1;
    if (which == 1) {
        /* 12 literals, a 4-byte match at offset 13 (one byte before dst), 8 last literals */
        static const unsigned char block[] = {
            0xC0, 'A','B','C','D','E','F','G','H','I','J','K','L', 0x0D, 0x00,
            0x80, 's','t','u','v','w','x','y','z' };
        unsigned char* const mem = malloc(64);
        unsigned char* const dst = mem + 16;
        int r;
        memset(mem, '#', 64);   /* the byte before dst is '#' */
        r = LZ4_decompress_safe((const char*)block, (char*)dst, (int)sizeof(block), 24);
        printf("bug1: decoder returned %d", r);
        if (r == 24) printf(", output byte 12 is '%c' (read from before dst): silently corrupted", dst[12]);
        printf("\n");
        free(mem);
        return 0;
    }
    if (which == 2) {
        /* a block of 5 last literals, decoded into a 4-byte dst */
        static const unsigned char block[] = { 0x50, 'a','b','c','d','e' };
        unsigned char* const mem = malloc(64);
        unsigned char* const dst = mem + 16;
        int r;
        memset(mem, '#', 64);
        r = LZ4_decompress_safe((const char*)block, (char*)dst, (int)sizeof(block), 4);
        printf("bug2: decoder returned %d", r);
        if (dst[4] != '#') printf(", the byte after dst became '%c': heap overwritten", dst[4]);
        printf("\n");
        free(mem);
        return 0;
    }
    return 2;
}
