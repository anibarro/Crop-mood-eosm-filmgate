/*
 * Dual ISO clips: the exposure changes every two rows, a pattern of 4 rows.  Scaled to the screen in one
 * step the rows beat with the screen lines (every 4th line on 1736x2214 when paused: 7.0 rows per line).
 *
 * So the picture is first made smaller by a whole number of rows and then scaled:
 *   by 4: every row of the result has the same mix of both exposures, whatever filter the scaler uses;
 *   by 2: sharper, clean only if the scaler averages row pairs and starts at the right row.  That is
 *         measured once per clip.
 * The engine's row step while playing (3) keeps the pattern: 0,3,6,9 are rows of the exposures A B B A.
 *
 * No camera calls in this file: tests/player_tests.c runs it on the computer.
 */

#ifndef _mlp_dual_h_
#define _mlp_dual_h_

#include <stdint.h>
#include <string.h>
#include "mlp_level.h"

/* Does the frame have two exposures?  1 yes, 0 no, -1 cannot tell (dark, or nothing but white).
 * bpp 14 (packed) or 16; black on the 14-bit scale; range: white - black.
 * The pairs can start on any row, also an odd one, so whole pairs are not compared: rows two apart have the
 * same colours and always the other exposure.  Even and odd rows are judged apart; both have to agree.
 * votes, for the info panel: even rows brighter / darker, odd rows brighter / darker, samples */
static int mlps_dual_iso(const uint8_t *frame, int bpp, int w, int h, int black, int range, int votes[5])
{
    int valid[2] = { 0, 0 };
    for (int i = 0; i < 5; i++) votes[i] = 0;
    if ((bpp != 14 && bpp != 16) || w < 256 || h < 256 || range < 1) return -1;
    for (int j = 0; j < 32; j++)
        for (int i = 0; i < 16; i++)
        {
            int y = (h / 34 * (j + 1)) & ~3, x = (w / 18 * (i + 1)) & ~7, s[6];
            for (int r = 0; r < 6; r++)
            {
                const uint16_t *line = (const uint16_t *)(frame + (y + r) * (w * bpp / 8));
                s[r] = 0;
                for (int n = 0; n < 8; n++) s[r] += (int) mlpl_get(line, x + n, bpp) - black;
            }
            for (int p = 0; p < 2; p++)
            {
                int one = s[p + 2], other = (s[p] + s[p + 4]) / 2;      /* sums of 8 pixels */
                int high = one > other ? one : other;
                if (high < 8 * range / 64 || (one > 7 * range && other > 7 * range)) continue;
                valid[p]++;
                if (one * 5 > other * 7) votes[2 * p]++;
                else if (other * 5 > one * 7) votes[2 * p + 1]++;
            }
        }
    votes[4] = valid[0] + valid[1];
    if (valid[0] < 40 || valid[1] < 40) return -1;
    for (int p = 0; p < 2; p++)
    {
        int up = votes[2 * p], down = votes[2 * p + 1];
        int most = up > down ? up : down, least = up > down ? down : up;
        if (most * 3 <= valid[p] || most <= 6 * least) return 0;
    }
    return 1;
}

/* The start of a clip file (len bytes): does its header say Dual ISO?  1 yes, 0 no, -1 it does not say.
 * Read here in file order: the block's time can be after all the frames. */
static int mlps_dual_tag(const uint8_t *head, int len)
{
    int pos = 0;
    while (pos + 24 <= len)
    {
        uint32_t size, mode;
        memcpy(&size, head + pos + 4, 4);
        if (!memcmp(head + pos, "VIDF", 4) || size < 16 || size > (uint32_t)(len - pos)) break;
        if (!memcmp(head + pos, "DISO", 4))
        {
            memcpy(&mode, head + pos + 16, 4);
            return mode != 0;
        }
        pos += size;
    }
    return -1;
}

/* pixel x of a row in ML's packed format (MSB first bit stream in 16-bit words) or 16-bit words */
static inline int mlps_px(const uint16_t *row, int x, int bpp)
{
    if (bpp == 16) return row[x];
    uint32_t bit = (uint32_t) x * bpp;
    uint32_t k = bit >> 4;
    uint32_t v = ((uint32_t) row[k] << 16) | row[k + 1];
    return (v >> (32 - bpp - (bit & 15))) & ((1 << bpp) - 1);
}

static inline int mlps_level(int v, int gain, int range)
{
    v = v * gain / range;
    return v < 0 ? 0 : v > 1023 ? 1023 : v;
}

/* a cell of 2 x 4 pixels of the clip for the thumbnails: R, G, B, 0..1023 (linear).
 * 4 rows, so that every colour has both exposures of a Dual ISO clip.  With 2 rows, red came from one and
 * blue from the other when the pairs start on an odd row: blue pictures, or blue and yellow stripes.
 * Each exposure is limited before the average, or clipped areas would turn pink. */
static void mlps_thumb_cell(const uint16_t *rows, int pitch_words, int x, int bpp, int black, int range, int rgb[3])
{
    rgb[0] = rgb[1] = rgb[2] = 0;
    for (int i = 0; i < 4; i += 2)
    {
        const uint16_t *r0 = rows + i * pitch_words, *r1 = r0 + pitch_words;
        /* daylight white balance for Canon sensors: 2.0, 1.5 */
        rgb[0] += mlps_level(mlps_px(r0, x, bpp) - black, 2048, range);
        rgb[1] += mlps_level(mlps_px(r0, x + 1, bpp) - black, 1024, range);
        rgb[1] += mlps_level(mlps_px(r1, x, bpp) - black, 1024, range);
        rgb[2] += mlps_level(mlps_px(r1, x + 1, bpp) - black, 1536, range);
    }
    rgb[0] /= 2; rgb[1] /= 4; rgb[2] /= 2;
}

/* how much of the pattern is left in a picture that was made smaller by 2: x10 levels */
static int mlps_line_noise(const uint8_t *pic, int pitch, int w, int rows)
{
    int sum = 0, n = 0;
    for (int y = 8; y + 8 <= rows - 8; y += 16)
        for (int x = 8; x < w - 8; x += 24)
        {
            int d = 0;
            for (int k = 0; k < 8; k++)
            {
                int v = pic[(y + k) * pitch + x * 2 + 1];
                d += (k & 1) ? v : -v;
            }
            sum += d < 0 ? -d : d;
            n++;
        }
    return n ? sum * 10 / (4 * n) : 0;
}

/* rows to combine for a picture of `rows` rows on `lines` lines.  half: 1 by two is clean, 0 it is not */
static inline int mlps_combine(int rows, int lines, int half)
{
    return rows / 4 >= lines || !half ? 4 : 2;
}

#endif
