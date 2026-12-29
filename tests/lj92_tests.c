/* Tests for modules/silent/lj92_table.h: the Huffman table made for the picture (Compression: Adaptive).
 * Frames coded with it are decoded with ML's own LJ92 decoder (modules/mlv_rec/lj92.c). */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "../modules/silent/lj92_table.h"
#include "../modules/mlv_rec/lj92.h"
#include "raw_pixblock.h"

static int failures = 0, checks = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void get_codes(const uint8_t t[48], int len[LJT_CLASSES], int code[LJT_CLASSES])
{
    int v = 16, c = 0;
    for (int i = 0; i < LJT_CLASSES; i++) len[i] = 0;
    for (int n = 1; n <= 16; n++, c <<= 1)
        for (int k = 0; k < t[n-1]; k++, v++) { len[t[v]] = n; code[t[v]] = c++; }
}

/* the best possible cost of the codes: every split of the code space, by dynamic programming over the
 * classes from the most to the least frequent (a second method, to check package-merge) */
static uint32_t best_cost(const uint32_t hist[LJT_CLASSES])
{
    enum { U = 1 << LJT_MAX_LEN };
    static uint32_t f[U + 1], g[U + 1];
    for (int u = 0; u <= U; u++) f[u] = u ? 0xFFFFFFFF : 0;
    for (int i = 0; i < LJT_CLASSES; i++)
    {
        for (int u = 0; u <= U; u++) g[u] = 0xFFFFFFFF;
        for (int u = 0; u < U; u++)
            if (f[u] != 0xFFFFFFFF)
                for (int n = 1; n <= LJT_MAX_LEN; n++)
                {
                    int to = u + (U >> n);
                    if (to <= U - 1 && f[u] + hist[i] * n < g[to]) g[to] = f[u] + hist[i] * n;
                }
        memcpy(f, g, sizeof(f));
    }
    uint32_t best = 0xFFFFFFFF, extra = 0;
    for (int u = 0; u < U; u++) if (f[u] < best) best = f[u];
    for (int i = 0; i < LJT_CLASSES; i++) extra += hist[i] * i;
    return best + extra;
}

static void check_table(const uint32_t hist[LJT_CLASSES], const char * what)
{
    uint8_t t[48];
    int len[LJT_CLASSES], code[LJT_CLASSES] = {0};
    ljt_build(hist, t);
    get_codes(t, len, code);
    int used = 0, count = 0;
    for (int i = 0; i < 16; i++) count += t[i];
    CHECK(count == LJT_CLASSES, "%s: %d codes", what, count);
    for (int i = 0; i < LJT_CLASSES; i++)
    {
        CHECK(len[i] >= 1 && len[i] <= LJT_MAX_LEN, "%s: class %d has %d bits", what, i, len[i]);
        CHECK(code[i] != (1 << len[i]) - 1, "%s: class %d has the code of all ones", what, i);
        used += (1 << LJT_MAX_LEN) >> len[i];
    }
    CHECK(used < (1 << LJT_MAX_LEN), "%s: more codes than fit", what);
    /* unseen classes weigh 1/16 of a sample each, so a hair above the best is right */
    uint32_t c = ljt_cost(hist, t), b = best_cost(hist);
    CHECK(c >= b && c <= b + 16, "%s: %u bits, the best is %u", what, c, b);
}

static uint8_t out[4000000];
static int pos, acc, nacc;
static void put(int v, int n)
{
    while (n--)
    {
        acc = acc << 1 | ((v >> n) & 1);
        if (++nacc == 8) { out[pos++] = acc; if (acc == 0xFF) out[pos++] = 0; acc = nacc = 0; }
    }
}

/* one component, predictor 1 */
static int encode(const uint16_t * im, int w, int h, const uint8_t t[48])
{
    int len[LJT_CLASSES], code[LJT_CLASSES] = {0};
    get_codes(t, len, code);
    pos = acc = nacc = 0;
    const uint8_t dht[] = { 0xFF, 0xD8, 0xFF, 0xC4, 0, 2 + 1 + 16 + LJT_CLASSES, 0 };
    memcpy(out, dht, sizeof(dht)); pos = sizeof(dht);
    memcpy(out + pos, t, 16 + LJT_CLASSES); pos += 16 + LJT_CLASSES;
    const uint8_t sof[] = { 0xFF, 0xC3, 0, 11, 14, h >> 8, h, w >> 8, w, 1, 0, 0x11, 0,
                            0xFF, 0xDA, 0, 8, 1, 0, 0, 1, 0, 0 };
    memcpy(out + pos, sof, sizeof(sof)); pos += sizeof(sof);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            int d = im[y*w+x] - (x ? im[y*w+x-1] : y ? im[(y-1)*w] : 8192);
            int c = 0;
            for (int a = abs(d); a; a >>= 1) c++;
            put(code[c], len[c]);
            put(d < 0 ? d + (1 << c) - 1 : d, c);
        }
    while (nacc) put(1, 1);
    out[pos++] = 0xFF; out[pos++] = 0xD9;
    return pos;
}

int main(void)
{
    char what[80];

    /* 1. the packed pixels are read as raw.h reads them */
    srand(1);
    for (int i = 0; i < 2000; i++)
    {
        uint16_t w[7];
        for (int j = 0; j < 7; j++) w[j] = rand() ^ rand() << 7;
        struct raw_pixblock b;
        memcpy(&b, w, sizeof(b));
        int p[8] = { b.a, b.b_hi << 12 | b.b_lo, b.c_hi << 10 | b.c_lo, b.d_hi << 8 | b.d_lo,
                     b.e_hi << 6 | b.e_lo, b.f_hi << 4 | b.f_lo, b.g_hi << 2 | b.g_lo, b.h };
        uint32_t got[LJT_CLASSES] = {0}, want[LJT_CLASSES] = {0};
        ljt_count_block(w, got);
        for (int j = 2; j < 8; j++) { int c = 0; for (int a = abs(p[j] - p[j-2]); a; a >>= 1) c++; want[c]++; }
        CHECK(!memcmp(got, want, sizeof(got)), "block %d counted wrong", i);
    }

    /* 2. tables: right and the best possible, for all kinds of pictures (also black and pure noise) */
    for (int k = 0; k < 400; k++)
    {
        uint32_t h[LJT_CLASSES];
        double c = (k % 40) / 2.5, s = 0.3 + (k / 40) * 0.5;
        for (int i = 0; i < LJT_CLASSES; i++)
            h[i] = 6144 * exp(-(i-c)*(i-c) / (2*s*s)) / (s * 2.5) + (k & 1 ? rand() % 9 : 0);
        snprintf(what, sizeof(what), "picture %d", k);
        check_table(h, what);
    }
    uint32_t none[LJT_CLASSES] = {0}, one[LJT_CLASSES] = { 6144 }, top[LJT_CLASSES] = {0};
    top[14] = 6144;
    check_table(none, "nothing counted"); check_table(one, "flat"); check_table(top, "all largest");

    /* 3. frames coded with the tables come back exact, whichever picture the table was made for */
    enum { W = 640, H = 200 };
    static uint16_t im[W*H], back[W*H];
    for (int k = 0; k < 36; k++)
    {
        int noise = 1 << (k % 12), other = k / 12;      /* table made for: this picture, a flat one, a noisy one */
        uint32_t hist[LJT_CLASSES] = {0};
        for (int i = 0; i < W*H; i++)
            im[i] = k % 12 == 11 ? rand() & 16383 : (2048 + i % W + rand() % noise) & 16383;
        for (int i = 1; i < W*H; i++) { int c = 0; for (int a = abs(im[i] - im[i-1]); a; a >>= 1) c++; hist[c]++; }
        uint8_t t[48];
        ljt_build(other == 0 ? hist : other == 1 ? one : top, t);
        int n = encode(im, W, H, t), w, h, bits, comp;
        lj92 lj;
        int r = lj92_open(&lj, out, n, &w, &h, &bits, &comp);
        CHECK(r == LJ92_ERROR_NONE && w == W && h == H && bits == 14, "frame %d: not opened (%d: %dx%d, %d bits)", k, r, w, h, bits);
        if (r != LJ92_ERROR_NONE) continue;
        r = lj92_decode(lj, back, W, 0, 0, 0);
        lj92_close(lj);
        CHECK(!memcmp(im, back, sizeof(im)), "frame %d: decoded wrong (%d)", k, r);
        if (other == 0)
        {
            double est = ljt_cost(hist, t) / 8.0;
            CHECK(fabs(n - est) < est * 0.02 + 200, "frame %d: %d bytes, estimated %.0f", k, n, est);
        }
    }

    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
