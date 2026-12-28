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
#include "mlp_level.h"

/* does the frame have two exposures?  1 yes, 0 no, -1 cannot tell (dark, or nothing but white).
 * bpp 14 (packed) or 16; black on the 14-bit scale; range: white - black */
static int mlps_dual_iso(const uint8_t *frame, int bpp, int w, int h, int black, int range)
{
    int up = 0, down = 0, valid = 0;
    if ((bpp != 14 && bpp != 16) || w < 256 || h < 256 || range < 1) return -1;
    for (int j = 0; j < 32; j++)
        for (int i = 0; i < 16; i++)
        {
            int y = (h / 34 * (j + 1)) & ~3, x = (w / 18 * (i + 1)) & ~7, s[3];
            for (int k = 0; k < 3; k++)
            {
                s[k] = 0;
                for (int r = 0; r < 2; r++)
                {
                    const uint16_t *line = (const uint16_t *)(frame + (y + 2 * k + r) * (w * bpp / 8));
                    for (int n = 0; n < 8; n++) s[k] += (int) mlpl_get(line, x + n, bpp) - black;
                }
            }
            int other = (s[0] + s[2]) / 2;                      /* sums of 16 pixels */
            int high = s[1] > other ? s[1] : other;
            if (high < 16 * range / 64 || (s[1] > 14 * range && other > 14 * range)) continue;
            valid++;
            if (s[1] * 5 > other * 7) up++;
            else if (other * 5 > s[1] * 7) down++;
        }
    if (valid < 40) return -1;
    int one = up > down ? up : down, two = up > down ? down : up;
    return one * 3 > valid && one > 6 * two;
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
