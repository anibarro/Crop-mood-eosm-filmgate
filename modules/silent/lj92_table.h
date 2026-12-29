/* A Huffman table made for the picture (LJ92 lossless).  Plain C, no camera headers: the same code
 * runs in tests/lj92_tests.c.
 *
 * Each pixel is coded as its difference from the pixel 2 to the left (same colour): a Huffman code for
 * the number of bits the difference needs (its class, 0..14), then those bits.  So a table only decides
 * what each class costs, and the best one follows from how often each class appears. */

#ifndef _lj92_table_h_
#define _lj92_table_h_

#include <stdint.h>
#include <string.h>

#define LJT_CLASSES 15
#define LJT_MAX_LEN 10      /* as Canon's table; decoders in the camera have seen nothing longer */

/* 8 pixels of a packed 14-bit row (struct raw_pixblock, 7 half-words): counts the classes of the 6
 * differences inside it */
static void ljt_count_block(const uint16_t w[7], uint32_t hist[LJT_CLASSES])
{
    int p[8] = {
        w[0] >> 2,
        (w[0] & 0x0003) << 12 | w[1] >> 4,
        (w[1] & 0x000F) << 10 | w[2] >> 6,
        (w[2] & 0x003F) << 8  | w[3] >> 8,
        (w[3] & 0x00FF) << 6  | w[4] >> 10,
        (w[4] & 0x03FF) << 4  | w[5] >> 12,
        (w[5] & 0x0FFF) << 2  | w[6] >> 14,
        w[6] & 0x3FFF,
    };
    for (int i = 2; i < 8; i++)
    {
        int d = p[i] - p[i-2];
        if (d < 0) d = -d;
        int c = 0;
        while (d) { c++; d >>= 1; }
        hist[c]++;
    }
}

/* The best table with codes of at most LJT_MAX_LEN bits (package-merge), as in a JPEG DHT: 16 bytes
 * BITS, then HUFFVAL, zeros up to 48 bytes.  Every class gets a code, also one that was not seen, and
 * the code of all ones stays unused, as JPEG asks (a 16th symbol that never appears takes it).
 * Not reentrant (static work space: the compression task has a small stack). */
static void ljt_build(const uint32_t hist[LJT_CLASSES], uint8_t table[48])
{
    enum { N = LJT_CLASSES + 1 };
    struct item { uint32_t w; uint8_t n[N]; };
    static struct item leaf[N], list[2*N], merged[2*N];

    /* the symbols, rarest first; the unused one is rarer than all */
    memset(leaf, 0, sizeof(leaf));
    uint8_t order[N];
    order[0] = LJT_CLASSES;
    for (int i = 0; i < LJT_CLASSES; i++)
    {
        int k = i + 1;
        while (k > 1 && hist[order[k-1]] > hist[i]) { order[k] = order[k-1]; k--; }
        order[k] = i;
    }
    for (int i = 0; i < N; i++)
    {
        leaf[i].w = i ? hist[order[i]] * 16 + 1 : 0;
        leaf[i].n[order[i]] = 1;
    }

    memcpy(list, leaf, sizeof(leaf));
    int len = N;
    for (int level = 1; level < LJT_MAX_LEN; level++)
    {
        /* pairs of the list, merged with the leaves (leaves first when equal) */
        int m = 0, l = 0;
        for (int p = 0; p + 1 < len; p += 2)
        {
            struct item pair = list[p];
            pair.w += list[p+1].w;
            for (int i = 0; i < N; i++) pair.n[i] += list[p+1].n[i];
            while (l < N && leaf[l].w <= pair.w) merged[m++] = leaf[l++];
            merged[m++] = pair;
        }
        while (l < N) merged[m++] = leaf[l++];
        memcpy(list, merged, m * sizeof(list[0]));
        len = m;
    }
    uint8_t lens[N];
    memset(lens, 0, sizeof(lens));
    for (int p = 0; p < 2*N - 2; p++)
        for (int i = 0; i < N; i++) lens[i] += list[p].n[i];

    memset(table, 0, 48);
    int v = 16;
    for (int n = 1; n <= LJT_MAX_LEN; n++)
        for (int i = 0; i < LJT_CLASSES; i++)       /* without the unused symbol: the last code */
            if (lens[i] == n) { table[n-1]++; table[v++] = i; }
}

/* bits that the counted differences take with a table; 0 = a class has no code */
static uint32_t ljt_cost(const uint32_t hist[LJT_CLASSES], const uint8_t table[48])
{
    uint8_t lens[LJT_CLASSES];
    memset(lens, 0, sizeof(lens));
    int v = 16;
    for (int n = 1; n <= 16; n++)
        for (int k = 0; k < table[n-1] && v < 32; k++, v++)
            if (table[v] < LJT_CLASSES) lens[table[v]] = n;
    uint32_t bits = 0;
    for (int i = 0; i < LJT_CLASSES; i++)
    {
        if (!lens[i]) return 0;
        bits += hist[i] * (lens[i] + i);
    }
    return bits;
}

#endif
