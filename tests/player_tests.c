/* Host test for modules/mlv_play/mlp_render.h
 * - packed 10/12/14-bit extraction against a bit-by-bit reference
 * - 14-bit extraction against the core's struct raw_pixblock layout
 * - rendered UYVY words against a straightforward reference renderer
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../modules/mlv_play/mlp_render.h"
#include "../modules/mlv_play/mlp_skip.h"

/* core layout, copied from src/raw.h for the cross-check */
struct raw_pixblock
{
    unsigned int b_hi: 2;
    unsigned int a: 14;
    unsigned int c_hi: 4;
    unsigned int b_lo: 12;
    unsigned int d_hi: 6;
    unsigned int c_lo: 10;
    unsigned int e_hi: 8;
    unsigned int d_lo: 8;
    unsigned int f_hi: 10;
    unsigned int e_lo: 6;
    unsigned int g_hi: 12;
    unsigned int f_lo: 4;
    unsigned int h: 14;
    unsigned int g_lo: 2;
} __attribute__((packed,aligned(2)));

static int core_get14(void *buf, int pitch, int x, int y)
{
    struct raw_pixblock *p = (void *)((char *)buf + y * pitch + (x / 8) * 14);
    switch (x % 8) {
        case 0: return p->a;
        case 1: return p->b_lo | (p->b_hi << 12);
        case 2: return p->c_lo | (p->c_hi << 10);
        case 3: return p->d_lo | (p->d_hi << 8);
        case 4: return p->e_lo | (p->e_hi << 6);
        case 5: return p->f_lo | (p->f_hi << 4);
        case 6: return p->g_lo | (p->g_hi << 2);
        case 7: return p->h;
    }
    return 0;
}

/* ML packing: MSB-first bit stream over little-endian 16-bit words */
static void pack(uint16_t *words, const uint32_t *px, int n, int bpp)
{
    for (int i = 0; i < n; i++)
        for (int b = 0; b < bpp; b++)
        {
            int bit = (px[i] >> (bpp - 1 - b)) & 1;
            int pos = i * bpp + b;
            if (bit) words[pos >> 4] |= (uint16_t)(1u << (15 - (pos & 15)));
        }
}

static uint32_t rnd_state = 12345;
static uint32_t rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return rnd_state >> 8; }

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; if (fails < 20) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t ref_word(const uint32_t *img, int xres, int yr, int xr, int bpp_val_shift,
                         const struct mlp_lut *lut, int gray)
{
    (void) bpp_val_shift;
    uint32_t r  = img[yr * xres + xr];
    uint32_t g1 = img[yr * xres + xr + 1];
    uint32_t g2 = img[(yr + 1) * xres + xr];
    uint32_t b  = img[(yr + 1) * xres + xr + 1];
    if (gray) return mlp_gray(lut->g[g1 >> lut->shift]);
    return mlp_uyvy(lut->rb[r >> lut->shift], lut->g[((g1 + g2) / 2) >> lut->shift], lut->rb[b >> lut->shift]);
}

static void test_format(int bpp, int xres, int yres)
{
    int n = xres * yres;
    uint32_t *img = malloc(n * sizeof(uint32_t));
    uint32_t max = (bpp == 32) ? 0xFFFFFFFF : (1u << bpp) - 1;
    for (int i = 0; i < n; i++) img[i] = rnd() & max;

    int row_bytes = mlp_row_bytes(xres, bpp);
    uint8_t *buf = calloc(row_bytes * yres + 64, 1);
    for (int y = 0; y < yres; y++)
    {
        if (bpp == 16)
            for (int x = 0; x < xres; x++) ((uint16_t *)(buf + y * row_bytes))[x] = img[y * xres + x];
        else
            pack((uint16_t *)(buf + y * row_bytes), &img[y * xres], xres, bpp);
    }

    /* single pixel extraction */
    if (bpp != 16)
    {
        uint32_t mask = (1u << bpp) - 1;
        for (int y = 0; y < yres; y++)
            for (int x = 0; x < xres; x++)
            {
                uint32_t b0 = x * bpp;
                uint32_t v = mlp_px_packed((uint16_t *)(buf + y * row_bytes), b0 >> 4, 32 - (b0 & 15) - bpp, mask);
                CHECK(v == img[y * xres + x], "bpp %d px %d,%d got %u want %u", bpp, x, y, v, img[y * xres + x]);
                if (bpp == 14)
                {
                    int c = core_get14(buf, row_bytes, x, y);
                    CHECK((uint32_t) c == v, "core layout 14-bit px %d,%d core %d mlp %u", x, y, c, v);
                }
            }
    }

    /* full render: 720-wide display, arbitrary scale with out-of-range columns */
    struct mlp_lut *lut = calloc(1, sizeof(*lut));
    int black = (bpp == 16) ? 2048 << 2 : 2048 >> (14 - bpp);
    int white = (bpp == 16) ? 15000 << 2 : 15000 >> (14 - bpp);
    if (bpp == 16) { black = 2048 << 2; white = 15000 << 2; }
    CHECK(mlp_lut_update(lut, bpp, black, white, log2f) == 1, "lut build");
    CHECK(mlp_lut_update(lut, bpp, black, white, log2f) == 0, "lut cached");
    CHECK(lut->g[(white >> lut->shift)] >= 250, "white is bright (%d)", lut->g[(white >> lut->shift)]);
    CHECK(lut->g[(black >> lut->shift)] == 0, "black is black");

    int words = 360;
    int raw_x[360];
    for (int k = 0; k < words; k++) raw_x[k] = (k * 2 * xres) / 700 - 8; /* some <0 and >xres-2 */
    struct mlp_col cols[360];
    mlp_cols_build(cols, raw_x, words, xres, bpp);

    for (int gray = 0; gray < 2; gray++)
        for (int yr = 0; yr + 1 < yres; yr += 2)
        {
            uint32_t out[360];
            mlp_render_line(out, (uint16_t *)(buf + yr * row_bytes), (uint16_t *)(buf + (yr + 1) * row_bytes),
                            cols, words, bpp, lut, gray);
            for (int k = 0; k < words; k++)
            {
                int xr = raw_x[k];
                uint32_t want = (xr < 0 || xr > xres - 2) ? 0 : ref_word(img, xres, yr, xr & ~1, 0, lut, gray);
                CHECK(out[k] == want, "bpp %d gray %d row %d word %d got %08x want %08x", bpp, gray, yr, k, out[k], want);
            }
        }

    printf("bpp %2d %dx%d ok\n", bpp, xres, yres);
    free(img); free(buf); free(lut);
}

static void test_yuv(void)
{
    /* gray input gives U = V = 0 (DIGIC 4/5 signed packing) */
    for (int v = 0; v < 256; v++)
    {
        uint32_t w = mlp_uyvy(v, v, v);
        int y = (w >> 8) & 0xFF;
        int u = (int8_t)(w & 0xFF), vv = (int8_t)((w >> 16) & 0xFF);
        CHECK(((w >> 24) & 0xFF) == (uint32_t) y, "Y twice");
        CHECK(abs(y - v) <= 1 && abs(u) <= 1 && abs(vv) <= 1, "gray %d -> y %d u %d v %d", v, y, u, vv);
    }
    uint32_t red = mlp_uyvy(255, 0, 0);
    CHECK((int8_t)((red >> 16) & 0xFF) > 100, "red has V > 0");
    uint32_t blue = mlp_uyvy(0, 0, 255);
    CHECK((int8_t)(blue & 0xFF) > 100, "blue has U > 0");
}

/* ---- fewer rows while playing (mlp_skip.h), with the engine's real register set-up ---- */
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#define COUNT(x) ((int)(sizeof(x) / sizeof((x)[0])))
#define UNCACHEABLE(x) (x)
#define fio_malloc malloc
#define fio_free free
#define MLP3_LIST8_ROM 0
#define MLP3_ARGS_WORDS 64
#define MLP3_LIST8_PAIRS 0
enum { MLPE_A_LIST8, MLPE_A_LIST28, MLPE_A_LIST32, MLPE_A_RD1_ADDR, MLPE_A_RD1_OFF, MLPE_A_WR1_ADDR };
static uint32_t mlp3_list28[1], mlp3_list32[1];
static uint32_t regs[0x100 / 4];        /* C0F26A00..: the frame's EDMAC channel */
static uint32_t *mlpe_list_copy(const uint32_t *src, int pairs) { (void) src; (void) pairs; return malloc(4); }
static void mlpe_list_set(uint32_t *l, uint32_t reg, uint32_t val)
{
    (void) l;
    if ((reg & ~0xFFu) == 0xC0F26A00u) regs[(reg & 0xFF) / 4] = val;
}
/* addresses are not used here: they only fit 32 bits on the camera */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"
#include "mlp_geometry_snippet.h"
#pragma GCC diagnostic pop

/* walks the EDMAC as the hardware does; every row read must be a whole step from the last one */
static void walk(int w, int h, int bpp, int step)
{
    int gh = step > 1 ? (h / step) & ~1 : h;
    int row = w * bpp / 8;
    if (!mlpe_setup_geometry(w, gh, bpp, step, h)) { printf("geometry %dx%d refused\n", w, h); fails++; return; }
#define R(o) ((int32_t) regs[(o) / 4])
    int xn = R(0x0C) & 0xFFFF, yn = (uint32_t) R(0x0C) >> 16;
    int xb = R(0x10) & 0xFFFF, xa = R(0x14) & 0xFFFF, ya = (uint32_t) R(0x14) >> 16;
    int64_t start = (step > 1 ? (int64_t)(MLPS_FIRST - 1) * row : 0) + row, p = start;
    int shown = mlps_shown_rows(h), valid = step > 1 ? (shown / step) & ~1 : shown;
    for (int j = 0; j <= yn; j++)
        for (int i = 0; i <= xn; i++)
        {
            int last = i == xn, x = last ? xb : xa;
            for (int k = 0; k <= ya; k++)
            {
                /* where the tiling needs this row of this tile */
                int64_t want = start + (int64_t)(j * 432 + k) * step * row + i * (288 * bpp / 8);
                if (p != want) { printf("%dx%d step %d: tile %d,%d row %d reads the wrong place\n", w, h, step, i, j, k); fails++; return; }
                int r = j * 432 + k;            /* row as the engine counts them */
                int s = (step > 1 ? MLPS_FIRST : 1) + r * step;
                if (((s & 1) == 1) != ((r & 1) == 0)) { printf("colour order\n"); fails++; return; }
                if (step > 1 && r < valid + MLPS_MARGIN && (s < -MLPS_HEAD_ROWS || s >= h + MLPS_TAIL_ROWS))
                    { printf("%dx%d reads row %d\n", w, h, s); fails++; return; }
                if (k < ya) p += x + (last ? R(0x18) : R(0x20));
                else p += x + (last ? R(0x28) : R(0x24));
            }
        }
    /* same output buffer with and without the step */
    void *out = mlpe.out;
    mlpe_setup_geometry(w, h, bpp, 1, h);
    if (step > 1 && mlpe.out != out) { printf("output buffer replaced\n"); fails++; }
    /* output row r shows clip row 1 + r + 13 with every row, FIRST + 3 (r + 13) with the step: the
     * middle row of the three it stands for */
    if (step > 1 && (MLPS_FIRST + step * 13) - (1 + 13) != 0) { printf("picture moves\n"); fails++; }
}

static void test_edges(int w, int h, int bpp)
{
    int row = w * bpp / 8, head = MLPS_HEAD_ROWS * row, tail = MLPS_TAIL_ROWS * row, guard = 64;
    uint8_t *m = malloc(guard + head + h * row + tail + guard), *tmp = malloc(4 * row);
    uint8_t *f = m + guard + head;
    memset(m, 0xEE, guard + head + h * row + tail + guard);
    for (int y = 0; y < h; y++) memset(f + y * row, y & 0x7F, row);
    for (int pass = 0; pass < 2; pass++) mlps_fill_edges(f, row, h, tmp);
    for (int y = 0; y < h; y++) if (f[y * row] != (y & 0x7F) || f[y * row + row - 1] != (y & 0x7F)) { printf("frame changed\n"); fails++; break; }
    for (int i = 0; i < guard; i++) if (m[i] != 0xEE || f[h * row + tail + i] != 0xEE) { printf("written outside\n"); fails++; break; }
    int valid = (mlps_shown_rows(h) / MLPS_STEP) & ~1;
    for (int r = 0; r < valid + MLPS_MARGIN; r++)
    {
        int s = MLPS_FIRST + MLPS_STEP * r;
        if (f[s * row] != (mlps_source_row(s, h) & 0x7F) || f[s * row + row - 1] != f[s * row] || ((mlps_source_row(s, h) ^ s) & 1))
            { printf("edge row %d not filled\n", s); fails++; break; }
    }
    free(m); free(tmp);
}

static void test_step(void)
{
    /* clip, screen lines, expected step */
    static const int c[][4] = {
        {1736,2214,306,3}, {1736,2928,405,3}, {1736,2214,480,3}, {2520,1080,308,3},
        {1736,1160,480,1}, {1920,1080,405,1}, {1728,864,360,1}, {1736,2214,1080,1}, {1736,2214,0,1},
    };
    for (int i = 0; i < COUNT(c); i++)
        if (mlps_step(c[i][0], c[i][1], c[i][2]) != c[i][3]) { printf("step of %dx%d on %d lines\n", c[i][0], c[i][1], c[i][2]); fails++; }
    static const int size[][2] = { {1736,2214}, {1736,2928}, {1736,1844}, {1288,2214}, {2520,1080}, {2520,1418}, {3072,1306} };
    static const int bpps[] = { 10, 12, 14, 16 };
    for (int i = 0; i < COUNT(size); i++)
        for (int b = 0; b < 4; b++)
        {
            walk(size[i][0], size[i][1], bpps[b], 1);
            walk(size[i][0], size[i][1], bpps[b], 3);
            test_edges(size[i][0], size[i][1], bpps[b]);
        }
    printf("row step ok if no message above\n");
}

int main(void)
{
    test_step();
    test_yuv();
    int sizes[][2] = { {1736, 16}, {1280, 12}, {2520, 10}, {64, 6} };
    int bpps[] = { 10, 12, 14, 16 };
    for (unsigned b = 0; b < 4; b++)
        for (unsigned s = 0; s < 4; s++)
            test_format(bpps[b], sizes[s][0], sizes[s][1]);
    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("all ok\n");
    return 0;
}
