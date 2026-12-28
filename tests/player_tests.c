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
#include "../modules/mlv_play/mlp_level.h"
#include "../modules/mlv_play/mlp_dual.h"

/* as in modules/mlv_rec/mlv.h */
typedef struct { uint16_t fileNumber; uint8_t empty, frameType; uint64_t frameOffset; } mlv_xref_t;
#define MLV_FRAME_VIDF 1
#define MLV_FRAME_AUDF 2
#include "../modules/mlv_play/mlp_index.h"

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
    if (!mlpe_setup_geometry(w, gh, bpp, step)) { printf("geometry %dx%d refused\n", w, h); fails++; return; }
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

/* ---- clips with a lowered white level (mlp_level.h) ---- */

static void test_split(void)
{
    static const int whites[] = { 2870, 2900, 2965, 3740, 3817, 3895, 5336, 5560, 5735, 11000 };
    static const int bits[] = { 10, 10, 10, 11, 11, 11, 12, 12, 12, 14 };
    for (int i = 0; i < COUNT(whites); i++)
    {
        int g = (16200 - 2048) * 1000 / (whites[i] - 2048);
        struct mlpl_split s;
        for (int m = 1; m <= MLPL_METHODS; m++)
        {
            if (!mlpl_get_split(m, g, &s)) { printf("no split %d\n", m); fails++; continue; }
            if ((int) mlpl_entry(0x475, s.shading, s.max) > s.max || (int) mlpl_entry(0x7F0, s.wb, s.max) > s.max
                || s.shading < 1000 || s.wb < 1000) { printf("split %d does not fit\n", m); fails++; }
        }
        /* the first guess: right in the middle of the picture, and the white balance is kept */
        mlpl_get_split(mlpl_first_guess(g), g, &s);
        double red = mlpl_entry(0x7F0, s.wb, s.max) / 2032., green = mlpl_entry(0x400, s.wb, s.max) / 1024.;
        double got = mlpl_entry(512, s.shading, s.max) / 512. * green * (s.extra ? 2 : 1), want = g / 1e3;
        /* 12 bits hold 16.0x: 0.1 stop less than the oldest 10-bit clips (2870) need */
        if (got / want < 0.92 || got / want > 1.01) { printf("%d: gain %.2f instead of %.2f\n", whites[i], got, want); fails++; }
        if (fabs(red / green - 1) > 0.01) { printf("%d: colours change\n", whites[i]); fails++; }
        if (mlpl_get_split(0, g, &s)) { printf("method 0\n"); fails++; }
        if (mlpl_real_bits(14, 2048, whites[i]) != bits[i]) { printf("white %d: wrong depth\n", whites[i]); fails++; }
    }
    if (mlpl_real_bits(14, 2048, 16200) != 14 || mlpl_real_bits(12, 512, 4000) != 12) { printf("wrong depth\n"); fails++; }
}

static void test_half(int w, int h, int bpp)
{
    int step = mlpl_check_step(h), row = w * bpp / 8;
    uint32_t *px = malloc(w * h * 4);
    uint16_t *src = calloc(h, row + 2), *lut = malloc(32768);
    for (int i = 0; i < 16384; i++) lut[i] = (i * 5 + 3) & 16383;
    for (int i = 0; i < w * h; i++) px[i] = rnd() & 0x3FFF;
    for (int y = 0; y < h; y++)
    {
        if (bpp == 14) pack((uint16_t *)((uint8_t *) src + y * row), px + y * w, w, 14);
        else for (int x = 0; x < w; x++) src[y * w + x] = px[y * w + x] << 2 | (x & 3);
    }
    /* sizes as in mlpe_small_input */
    int gw = (w / 2) & ~7, gh = (h / (2 * step)) & ~1;
    if (!mlpe_setup_geometry(gw, gh, 0, step)) { printf("small geometry refused\n"); fails++; return; }
    int valid_h = (mlps_shown_rows(h) / (2 * step)) & ~1, valid_w = ((w - 48) / 2) & ~1;
    int rows = MIN(valid_h + MLPS_MARGIN + 2, mlpe.in_h - 1), blocks = MIN((valid_w + 48 + 7) / 8, mlpe.in_w / 8);
    if (valid_h > mlpe.out_h || rows < valid_h + MLPS_MARGIN + 1 || blocks * 8 < MIN(valid_w, mlpe.out_w) + 48)
        { printf("%dx%d: not enough input\n", w, h); fails++; }
    /* Dual ISO: as many rows of each exposure, and in order */
    int bright = 0, last = -1, inside = 0;
    for (int y = 0; y < rows; y++)
    {
        int s = mlpl_half_row(y, h, step);
        if (s < 2 || s >= h - 2) continue;
        inside++; bright += (s >> 1) & 1;
        if (s <= last) { printf("rows out of order\n"); fails++; break; }
        last = s;
    }
    if (inside < 100 || abs(2 * bright - inside) > 4) { printf("%dx%d: %d of %d rows are bright\n", w, h, bright, inside); fails++; }
    int pitch = mlpe.in_pitch, size = pitch * rows;
    uint8_t *dst = malloc(size + 64);
    for (int l = 0; l < 2; l++)
    {
        memset(dst, 0xEE, size + 64);
        mlpl_fill_half(dst, pitch, rows, blocks, (uint8_t *) src, bpp, w, h, step, l ? lut : NULL);
        for (int i = 0; i < 64; i++) if (dst[size + i] != 0xEE) { printf("small picture too long\n"); fails++; break; }
        for (int y = 0; y < rows; y++)
            for (int x = 0; x < blocks * 8; x++)
            {
                int sy = mlpl_half_row(y, h, step), sx = mlpl_half_col(x, w), want = 0;
                int ok = sy >= 0 && sy < h && sx >= 0 && sx < w && !((sx ^ x) & 1) && !((sy ^ y) & 1);
                if (ok) { want = px[sy * w + sx]; if (l) want = lut[want]; }
                if (!ok || core_get14(dst, pitch, x, y) != want)
                    { printf("%dx%d %d bit: wrong pixel %d,%d\n", w, h, bpp, x, y); fails++; y = rows; break; }
            }
    }
    free(px); free(src); free(lut); free(dst);
}

/* a developed picture: levels through a gain that may clip, or miss a colour */
static void picture(uint8_t *p, int w, int h, double bright, double gain, double red, double clip)
{
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            double l = MIN(bright * (0.2 + 0.8 * x / w) * gain, clip);
            p[(y * w + x) * 2 + 1] = (uint8_t) MIN(255.0, 255 * sqrt(l) + (rnd() & 3));
            p[(y * w + x) * 2] = (x & 1) ? (uint8_t)(int8_t)(30 * red * sqrt(l)) : (uint8_t)(int8_t) -10;
        }
}

static void test_compare(void)
{
    int w = 832, h = 1080;
    uint8_t *p = malloc(w * h * 2);
    static struct mlpl_cells ref, c;
    for (int k = 0; k < 3; k++)
    {
        double b = k == 0 ? 0.9 : k == 1 ? 0.3 : 0.02;
        picture(p, w, h, b, 1, 1, 1);        mlpl_measure(&ref, p, w * 2, w, h);
        picture(p, w, h, b, 1 / 15., 1, 1);  mlpl_measure(&c, p, w * 2, w, h);
        int plain = mlpl_difference(&ref, &c);
        if (!mlpl_can_tell(plain)) { printf("brightness %.2f: cannot tell\n", b); fails++; }
        if (mlpl_same(plain, plain, ref.mean)) { printf("no gain accepted\n"); fails++; }
        picture(p, w, h, b, 1.02, 1, 1);     mlpl_measure(&c, p, w * 2, w, h);
        if (!mlpl_same(mlpl_difference(&ref, &c), plain, ref.mean)) { printf("good gain refused at %.2f\n", b); fails++; }
        picture(p, w, h, b, 0.5, 1, 1);      mlpl_measure(&c, p, w * 2, w, h);
        if (mlpl_same(mlpl_difference(&ref, &c), plain, ref.mean)) { printf("half the gain accepted at %.2f\n", b); fails++; }
        if (k == 0)
        {
            picture(p, w, h, b, 1, 1, 0.35); mlpl_measure(&c, p, w * 2, w, h);
            if (mlpl_same(mlpl_difference(&ref, &c), plain, ref.mean)) { printf("clipped picture accepted\n"); fails++; }
            picture(p, w, h, b, 1, -1, 1);   mlpl_measure(&c, p, w * 2, w, h);
            if (mlpl_same(mlpl_difference(&ref, &c), plain, ref.mean)) { printf("wrong colours accepted\n"); fails++; }
        }
    }
    /* no exact match: rather a bit dark than without its colour */
    picture(p, w, h, 0.5, 1, 1, 1);     mlpl_measure(&ref, p, w * 2, w, h);
    picture(p, w, h, 0.5, 0.6, 1, 1);   mlpl_measure(&c, p, w * 2, w, h);
    int dark = mlpl_difference(&ref, &c);
    picture(p, w, h, 0.5, 1, -1, 1);    mlpl_measure(&c, p, w * 2, w, h);
    if (mlpl_difference(&ref, &c) <= dark) { printf("wrong colours preferred\n"); fails++; }
    picture(p, w, h, 0, 1, 1, 1);  mlpl_measure(&ref, p, w * 2, w, h);
    picture(p, w, h, 0, 1, 1, 1);  mlpl_measure(&c, p, w * 2, w, h);
    if (mlpl_can_tell(mlpl_difference(&ref, &c))) { printf("black frame used\n"); fails++; }
    free(p);
}

static void test_level(void)
{
    test_split();
    static const int size[][2] = { {1736,2214}, {1736,2928}, {1288,2214}, {2520,1080}, {1736,1160}, {1920,1080}, {1728,864}, {1280,540} };
    for (int i = 0; i < COUNT(size); i++)
        for (int b = 14; b <= 16; b += 2) test_half(size[i][0], size[i][1], b);
    test_compare();
    printf("lowered white level ok if no message above\n");
}

/* block sizes from the index: two files, sound blocks written later than their time, unused gaps */
static int test_index(void)
{
    enum { N = 900 };
    static mlv_xref_t x[N];
    static uint32_t size[N];
    uint64_t end[2] = { 3000000000ull, 0 };         /* passes 32 bits */
    int bad = 0;
    uint32_t largest = 0;
    srand(5);
    for (int i = 0; i < N; i++)
    {
        int f = i >= 500;
        if (i == 500) end[1] = end[0] - 20001280;    /* same positions in both files */
        x[i].fileNumber = f;
        x[i].frameType = i % 5 == 4 ? MLV_FRAME_AUDF : MLV_FRAME_VIDF;
        x[i].frameOffset = end[f];
        size[i] = x[i].frameType == MLV_FRAME_AUDF ? 8192 : 512 * (6000 + rand() % 2500);
        end[f] += size[i];
        if (x[i].frameType == MLV_FRAME_VIDF && size[i] > largest) largest = size[i];
    }
    /* sorted by time: the sound comes some places earlier */
    for (int i = 0; i < N; i++)
        if (x[i].frameType == MLV_FRAME_AUDF)
            for (int k = i; k > i - 4; k--)
            {
                mlv_xref_t t = x[k]; x[k] = x[k - 1]; x[k - 1] = t;
                uint32_t z = size[k]; size[k] = size[k - 1]; size[k - 1] = z;
            }
    for (int i = 0; i < N; i++)
        if (mlpx_room(x, N, i, end[x[i].fileNumber]) != size[i]) bad++;
    if (mlpx_largest(x, N, end, 2, 7000000) != largest) bad++;
    if (mlpx_largest(x, N, end, 2, largest - 1) != largest - 1) bad++;
    if (mlpx_largest(x, N, end, 1, 7000000) != 7000000) bad++;       /* unknown file: no promise */
    if (mlpx_room(x, N, N - 1, x[N - 1].frameOffset) != 0) bad++;    /* nothing after it */
    printf("block sizes from the index: %d wrong\n", bad);
    return bad;
}

/* a scene with texture, a dark and a white part, in one or two exposures (ratio: dark rows) */
static int dual_of(int bpp, double ratio, int first, double bright, int range)
{
    int w = 1736, h = 2214, row = w * bpp / 8;
    uint32_t *px = calloc(w, 4);
    uint8_t *f = calloc(h, row + 2);
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w; x++)
        {
            double v = bright * (0.02 + 1.3 * x / w) * (1 + 0.5 * sin(y / 9.)) * (y > 1700 ? 0.02 : 1) * (((x ^ y) & 1) ? 1 : 0.6);
            if ((((y + first) >> 1) & 1)) v *= ratio;
            px[x] = 2048 + (int) MIN(v * range, range) + rnd() % 9;
        }
        if (bpp == 14) pack((uint16_t *)(f + y * row), px, w, 14);
        else for (int x = 0; x < w; x++) ((uint16_t *)(f + y * row))[x] = px[x] << 2;
    }
    int votes[5], r = mlps_dual_iso(f, bpp, w, h, 2048, range, votes);
    free(px); free(f);
    return r;
}

/* the header of a clip: blocks of 4 name, 4 size, 8 time, contents */
static int tag_of(const char *names, uint32_t mode, int len)
{
    static uint8_t f[4096];
    int pos = 0;
    memset(f, 0, sizeof(f));
    for (; *names; names += 4)
    {
        uint32_t size = !memcmp(names, "MLVI", 4) ? 52 : !memcmp(names, "DISO", 4) ? 24 : !memcmp(names, "VIDF", 4) ? 100000 : 180;
        memcpy(f + pos, names, 4); memcpy(f + pos + 4, &size, 4);
        if (size == 24) memcpy(f + pos + 16, &mode, 4);
        pos += size == 100000 ? 200 : size;
    }
    return mlps_dual_tag(f, len ? len : (int) sizeof(f));
}

static void test_dual(void)
{
    if (tag_of("MLVIRAWIRAWCDISONULLVIDF", 1, 0) != 1 || tag_of("MLVIRAWIDISOVIDF", 0, 0) != 0 || tag_of("MLVIRAWINULLVIDFDISO", 1, 0) != -1
        || tag_of("MLVIRAWIDISO", 1, 250) != -1 || tag_of("", 1, 0) != -1 || tag_of("MLVI", 1, -1) != -1) { printf("Dual ISO block\n"); fails++; }
    static const int range[] = { 852, 1692, 3512, 14152 };
    for (int i = 0; i < 4; i++)
        for (int b = 14; b <= 16; b += 2)
        {
            if (dual_of(b, 1, 0, 0.8, range[i]) != 0) { printf("one exposure taken for two (%d)\n", range[i]); fails++; }
            for (int first = 0; first < 4; first++)
                if (dual_of(b, 0.125, first, 0.8, range[i]) != 1 || dual_of(b, 0.25, first, 1.5, range[i]) != 1
                    || dual_of(b, 0.5, first, 0.6, range[i]) != 1) { printf("two exposures not seen (%d, %d bit, row %d)\n", range[i], b, first); fails++; }
            if (dual_of(b, 1, 0, 0, range[i]) != -1) { printf("black frame decided\n"); fails++; }
        }
    /* made smaller by 2 or 4 with a scaler that averages: what is left of the lines */
    for (int step = 1; step <= 3; step += 2)
    {
        enum { W = 720, H = 800 };
        static uint8_t in[H * W * 2], out[H * W * 2];
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) in[(y * W + x) * 2 + 1] = 60 + x / 8 + ((((14 + step * y) >> 1) & 1) ? 60 : 0);
        int noise[2];
        for (int first = 0; first < 2; first++)
        {
            for (int y = 0; y < H / 2 - 1; y++)
                for (int x = 0; x < W; x++)
                    out[(y * W + x) * 2 + 1] = (in[((2 * y + first) * W + x) * 2 + 1] + in[((2 * y + 1 + first) * W + x) * 2 + 1]) / 2;
            noise[first] = mlps_line_noise(out, W * 2, W, H / 2 - 1);
        }
        int good = step == 1 ? 1 : 0;
        if (noise[good] > 5 || noise[!good] < 400) { printf("step %d: lines %d %d\n", step, noise[0], noise[1]); fails++; }
        /* by 4 with a scaler that just takes a row */
        for (int y = 0; y < H / 4; y++) memcpy(out + y * W * 2, in + 4 * y * W * 2, W * 2);
        if (mlps_line_noise(out, W * 2, W, H / 4) > 5) { printf("lines left with 4 rows\n"); fails++; }
    }
    if (mlps_combine(2186, 312, 1) != 4 || mlps_combine(728, 312, 1) != 2 || mlps_combine(728, 312, 0) != 4) { printf("rows to combine\n"); fails++; }
    /* thumbnails: a grey subject stays grey, whatever row the pairs start on; also where one exposure clips */
    for (int first = 0; first < 4; first++)
        for (int row = 0; row <= 4; row += 2)
            for (int level = 100; level <= 6400; level *= 4)
                for (int b = 14; b <= 16; b += 2)
                {
                    uint32_t px[16];
                    uint16_t f[8 * 16] = { 0 };
                    int rgb[3], range = 852, words = 16 * b / 16;
                    for (int y = 0; y < 8; y++)
                    {
                        for (int x = 0; x < 16; x++)
                        {
                            double gain = (y & 1) == (x & 1) ? ((y & 1) ? 1.5 : 2) : 1;     /* R G / G B */
                            double v = level / gain / ((((y + first) >> 1) & 1) ? 8 : 1);
                            px[x] = 2048 + (int) MIN(v, range);
                        }
                        if (b == 14) pack(f + y * words, px, 16, 14);
                        else for (int x = 0; x < 16; x++) f[y * words + x] = px[x] << 2;
                    }
                    int k = b == 16 ? 4 : 1;
                    mlps_thumb_cell(f + row * words, words, 6, b, 2048 * k, range * k, rgb);
                    if (abs(rgb[0] - rgb[1]) > 6 || abs(rgb[2] - rgb[1]) > 6 || rgb[1] < 40)
                    {
                        printf("thumbnail: start %d row %d level %d: %d %d %d\n", first, row, level, rgb[0], rgb[1], rgb[2]);
                        fails++;
                    }
                }
    printf("dual iso ok if no message above\n");
}

int main(void)
{
    test_step();
    test_level();
    fails += test_index();
    test_dual();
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
