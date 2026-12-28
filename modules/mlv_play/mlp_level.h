/*
 * Clips with a lowered white level (mlv_lite's 10..12-bit lossless modes): the picture needs a gain.
 *
 * It is made on the image engine, where it costs nothing: two of the tables every develop job loads hold
 * gains (lens shading and white balance).  Which of them takes how much is not known, so once, on the first
 * frame of a clip with new levels, several ways to split the gain are tried and compared with the exact
 * picture, made with a level table on the CPU from a small copy of the frame.  The best one is used
 * from then on.  Playback itself never touches the pixels with the CPU.
 *
 * No camera calls in this file: tests/player_tests.c runs it on the computer.
 */

#ifndef _mlp_level_h_
#define _mlp_level_h_

#include <stdint.h>
#include "mlp_skip.h"

/* ---- how the gain is split ---- */

/* Seen on the camera (10-bit clips, 16.6x): shading 16.6x gave a picture darker than none, and so did 2x white
 * balance with 8.3x shading, whose entries go just over 4095.  So the values seem to have 12 bits and wrap
 * around.  The tables start at 512 (shading, 1.0) and up to 2032 (white balance, red), so within 12 bits
 * 8 x 2 = 16 seemed possible, but the white balance does not take 2x: difference 4300 (none: 1509).  What
 * works is one stop from C0F0E0F8 and the rest from the shading: 21, as good as exact. */

#define MLPL_METHODS 7

struct mlpl_split
{
    int shading, wb;        /* gains x1000 */
    int max;                /* largest table entry */
    int extra;              /* 1: C0F0E0F8, one stop more; 2: a guess, no good on the camera */
};

/* method 1..MLPL_METHODS; 0: no gain */
static inline int mlpl_get_split(int method, int gain, struct mlpl_split *s)
{
    s->shading = s->wb = 1000;
    s->max = 4095;
    s->extra = 0;
    switch (method)
    {
        case 1: break;
        case 2: s->wb = 2015; break;
        case 3: s->max = 8191; break;
        case 4: s->max = 8191; s->wb = 2015; break;
        case 5: s->max = 8191; s->wb = 4030; break;
        case 6: s->extra = 1; break;
        case 7: s->extra = 2; break;
        default: return 0;
    }
    if (s->wb > gain) s->wb = gain;
    s->shading = (int)((int64_t) gain * 1000 / s->wb);
    if (s->extra) s->shading /= 2;
    if (s->shading < 1000) s->shading = 1000;
    return 1;
}

/* until the check has an answer */
static inline int mlpl_first_guess(int gain)
{
    return gain < 3580 ? 1 : 6;         /* the largest shading entry is 1141; 6: exact on the camera (10-bit) */
}

/* a table entry never wraps: too little gain in the corners is better than a black hole */
static inline uint32_t mlpl_entry(uint32_t value, int gain, int max)
{
    uint32_t v = (uint32_t)((uint64_t) value * gain / 1000);
    return v > (uint32_t) max ? (uint32_t) max : v;
}

/* the depth a clip was recorded with.  mlv_lite's 10..12-bit lossless modes store 14-bit values that
 * only reach a lower white level: about 2900, 3800 and 5600 */
static inline int mlpl_real_bits(int bits, int black, int white)
{
    if (bits != 14 || white <= black) return bits;
    int range = white - black;
    return range < 1250 ? 10 : range < 2500 ? 11 : range < 5500 ? 12 : bits;
}

/* ---- comparing two developed pictures ---- */

#define MLPL_CX 16
#define MLPL_CY 12
#define MLPL_SUB 6

struct mlpl_cells { int16_t y[MLPL_CX * MLPL_CY], u[MLPL_CX * MLPL_CY], v[MLPL_CX * MLPL_CY]; int mean; };

/* average colour of 16 x 12 cells of a UYVY picture (signed chroma) */
static inline void mlpl_measure(struct mlpl_cells *c, const uint8_t *pic, int pitch, int w, int h)
{
    int total = 0;
    for (int j = 0; j < MLPL_CY; j++)
        for (int i = 0; i < MLPL_CX; i++)
        {
            int y = 0, u = 0, v = 0;
            for (int b = 0; b < MLPL_SUB; b++)
                for (int a = 0; a < MLPL_SUB; a++)
                {
                    int px = (i * MLPL_SUB + a) * w / (MLPL_CX * MLPL_SUB) & ~1;
                    int py = (j * MLPL_SUB + b) * h / (MLPL_CY * MLPL_SUB);
                    const uint8_t *p = pic + py * pitch + px * 2;
                    u += (int8_t) p[0]; y += p[1]; v += (int8_t) p[2];
                }
            int n = MLPL_SUB * MLPL_SUB, k = j * MLPL_CX + i;
            c->y[k] = y / n; c->u[k] = u / n; c->v[k] = v / n;
            total += y / n;
        }
    c->mean = total / (MLPL_CX * MLPL_CY);
}

/* average difference x10, brightness and colour.  Colour counts double: with no exact match, a picture that is
 * a bit dark is better than a green one */
static inline int mlpl_difference(const struct mlpl_cells *a, const struct mlpl_cells *b)
{
    int sum = 0;
    for (int k = 0; k < MLPL_CX * MLPL_CY; k++)
    {
        int y = a->y[k] - b->y[k], u = a->u[k] - b->u[k], v = a->v[k] - b->v[k];
        sum += 2 * (y < 0 ? -y : y) + 4 * ((u < 0 ? -u : u) + (v < 0 ? -v : v));
    }
    return sum * 5 / (MLPL_CX * MLPL_CY);
}

/* can this frame show whether a gain works?  plain: its difference without any gain */
static inline int mlpl_can_tell(int plain)
{
    return plain >= 60;
}

static inline int mlpl_same(int diff, int plain, int mean)
{
    int limit = mean > 50 ? mean : 50;  /* x10: 5 levels, or a tenth of the brightness */
    return diff <= limit && diff * 3 <= plain;
}

/* ---- the small picture ---- */

/* For the check only: half as wide as the clip, with 1 / (2 * step) of its rows.  Complete 2x2 Bayer
 * cells, so the colour order stays.  Dual ISO clips change the exposure every two rows: the cells come
 * from both exposures in turn (they are an odd number of cells apart). */

static inline int mlpl_check_step(int h)
{
    return h >= 1080 ? 3 : h >= 720 ? 2 : 1;
}

static inline int mlpl_clamp(int s, int n)
{
    /* n is even; keeps odd / even */
    return s < 0 ? (s & 1) : s >= n ? n - 2 + (s & 1) : s;
}
static inline int mlpl_half_row(int i, int h, int step)     /* clip row for row i of the small picture */
{
    int cell = (i >> 1) - 6;
    return mlpl_clamp(12 + 4 * step * cell + 2 * (cell & 1) + (i & 1), h);
}
static inline int mlpl_half_col(int x, int w)
{
    return mlpl_clamp(4 * (x >> 1) - 24 + (x & 1), w);
}

static inline void mlpl_pack(uint16_t *o, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                             uint32_t e, uint32_t f, uint32_t g, uint32_t h)
{
    o[0] = (a << 2) | (b >> 12);
    o[1] = ((b & 0xFFF) << 4) | (c >> 10);
    o[2] = ((c & 0x3FF) << 6) | (d >> 8);
    o[3] = ((d & 0xFF) << 8) | (e >> 6);
    o[4] = ((e & 0x3F) << 10) | (f >> 4);
    o[5] = ((f & 0xF) << 12) | (g >> 2);
    o[6] = ((g & 0x3) << 14) | h;
}

/* one pixel of a line on the 14-bit scale; frames are 14-bit packed or 16-bit (values in the top bits) */
static inline uint32_t mlpl_get(const uint16_t *line, int x, int bpp)
{
    if (bpp == 16) return line[x] >> 2;
    int bit = x * 14, at = bit & 15;
    const uint16_t *p = line + (bit >> 4);
    uint32_t v = (uint32_t) p[0] << 16;
    if (at > 2) v |= p[1];
    return (v >> (18 - at)) & 0x3FFF;
}

/* dst: 14-bit packed, rows x (8 * blocks); lut: 14-bit levels, or none */
static inline void mlpl_fill_half(uint8_t *dst, int dst_pitch, int rows, int blocks,
                                  const uint8_t *src, int bpp, int w, int h, int step, const uint16_t *lut)
{
    for (int i = 0; i < rows; i++)
    {
        const uint16_t *line = (const uint16_t *)(src + mlpl_half_row(i, h, step) * (w * bpp / 8));
        uint16_t *o = (uint16_t *)(dst + i * dst_pitch);
        for (int k = 0; k < blocks; k++, o += 7)
        {
            uint32_t t[8];
            for (int n = 0; n < 8; n++)
            {
                t[n] = mlpl_get(line, mlpl_half_col(8 * k + n, w), bpp);
                if (lut) t[n] = lut[t[n]];
            }
            mlpl_pack(o, t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7]);
        }
    }
}

#endif
