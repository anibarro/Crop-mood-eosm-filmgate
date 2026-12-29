/*
 * Fewer rows while playing, all of them when paused.
 *
 * Canon's decoder and the develop engine share hardware and take turns, so on large clips (1x3:
 * 1736x2214) their times add up to more than a frame.  The decoder needs the whole frame, but the
 * engine reads it by DMA with a row step of our choice: with a step of 3 rows it develops a third
 * of the picture.  The step is odd to keep the Bayer order (red/green rows and green/blue rows
 * still alternate).
 *
 * The engine's filters use 26 rows more than they put out, half of them above the picture.  With
 * the step that would cut 3 times more of the clip than the full picture does, and the picture would
 * move when pausing.  So the engine starts above the frame and ends below it; a few rows there
 * are filled with copies of the frame's first and last rows.
 *
 * No camera calls in this file: tests/player_tests.c runs it on the computer.
 */

#ifndef _mlp_skip_h_
#define _mlp_skip_h_

#include <stdint.h>
#include <string.h>

#define MLPS_STEP        3
#define MLPS_MARGIN      26             /* rows the engine reads beyond its output */
#define MLPS_FIRST       (-25)          /* first row read (odd: green/blue): 1 + 13 - 3 * 13 */
#define MLPS_HEAD_ROWS   26             /* room needed above the frame */
#define MLPS_TAIL_ROWS   60             /* and below */
#define MLPS_MIN_PIXELS  1800000        /* smaller clips are fast enough with every row */

/* row step for a clip shown on this many screen lines: never fewer rows than lines */
static inline int mlps_step(int w, int h, int lines)
{
    if (lines < 1 || w * h < MLPS_MIN_PIXELS || h / MLPS_STEP < lines) return 1;
    return MLPS_STEP;
}

/* rows of the clip the full size picture shows (see MLP7b in mlp_engine.h) */
static inline int mlps_shown_rows(int h)
{
    int v = h - 1 - MLPS_MARGIN;
    return (v < 32 ? 32 : v) & ~1;
}

/* the frame row whose copy stands in for row s: the nearest of the same colours (h is even) */
static inline int mlps_source_row(int s, int h)
{
    if (s < 0) return s & 1;
    if (s >= h) return h - 2 + (s & 1);
    return s;
}

/* fill the rows above and below the frame that the engine reads; tmp: 4 rows */
static inline void mlps_fill_edges(uint8_t *frame, int row_bytes, int h, uint8_t *tmp)
{
    memcpy(tmp, frame, 2 * row_bytes);
    memcpy(tmp + 2 * row_bytes, frame + (h - 2) * row_bytes, 2 * row_bytes);
    int n = mlps_shown_rows(h) / MLPS_STEP + MLPS_MARGIN + 1;
    for (int k = 0; k < n; k++)
    {
        int s = MLPS_FIRST + MLPS_STEP * k;
        if (s >= 0 && s < h) continue;
        int t = s < 0 ? (s & 1) : 2 + (s & 1);
        memcpy(frame + s * row_bytes, tmp + t * row_bytes, row_bytes);
    }
}

#endif
