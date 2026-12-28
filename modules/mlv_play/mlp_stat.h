/*
 * Where the time goes: averages over the last stretch of playback, shown under the clip
 * details while paused.  Counted only while playing, starts again with every Play.
 */

#ifndef _mlp_stat_h_
#define _mlp_stat_h_

enum { MLPT_READ, MLPT_DECODE, MLPT_DECLOCK, MLPT_FREE, MLPT_LOCK, MLPT_DEVELOP, MLPT_SCALE, MLPT_FLIP, MLPT_FRAME, MLPT_SMALL, MLPT_SLOT, MLPT_SOUND, MLPT_N };
enum { MLPX_BUSY, MLPX_LOCK, MLPX_TIMEOUT, MLPX_MEMORY, MLPX_SCALE, MLPX_CPU, MLPX_N };

static struct
{
    uint32_t us[MLPT_N], n[MLPT_N];
    uint32_t err[MLPX_N];
    uint32_t first_ms, last_ms, frames, skipped;
    int step, async, bufs, bpp;
} mlpt;

static volatile int mlpt_on = 0;

/* Dual ISO: rows combined before scaling, and the lines left with two (from row 0, from row 1) */
static int mlpt_combine, mlpt_lines[2] = { -1, -1 };
/* seen in the picture (1 yes, 0 no, -2 cannot tell), written in the clip; samples of mlps_dual_iso */
static int mlpt_dual[2] = { -1, -1 }, mlpt_votes[5];

/* lowered white level: the clip's level, the gain split in use, 1 checked / 2 not, and the differences
 * without a gain and with each split (-1: not tried) */
static int mlpt_white, mlpt_method, mlpt_state, mlpt_diff[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };

static inline uint32_t mlpt_now(void) { return (uint32_t) get_us_clock(); }

static void mlpt_add(int what, uint32_t since)
{
    if (!mlpt_on) return;
    uint32_t us = mlpt_now() - since;
    if (us > 2000000) return;           /* includes a pause */
    mlpt.us[what] += us;
    mlpt.n[what]++;
}

static void mlpt_fail(int what) { if (mlpt_on) mlpt.err[what]++; }

/* tenths of a ms per frame shown */
static int mlpt_avg(int what)
{
    return mlpt.n[what] ? (int)(mlpt.us[what] / mlpt.n[what] / 100) : 0;
}

/* called by the render task with every frame it shows */
static void mlpt_frame(int playing, int step, int bpp)
{
    if (!playing) { mlpt_on = 0; return; }
    uint32_t now = get_ms_clock();
    if (!mlpt_on)
    {
        memset(&mlpt, 0, sizeof(mlpt));
        mlpt.first_ms = now;
        mlpt_on = 1;
    }
    else mlpt.frames++;
    mlpt.last_ms = now;
    mlpt.step = step;
    mlpt.bpp = bpp;
}

#define MLPT_F(w) mlpt_avg(w) / 10, mlpt_avg(w) % 10

/* tenths: how often per frame shown */
static int mlpt_per(uint32_t n) { return mlpt.frames ? (int)(n * 10 / mlpt.frames) : 0; }

static void mlpt_text(char *a, char *b, char *c, int len)
{
    uint32_t ms = mlpt.last_ms - mlpt.first_ms;
    int fps10 = ms ? (int)(mlpt.frames * 10000 / ms) : 0;
    snprintf(a, len, "%d.%d fps  read %d.%d  dec %d.%d (lock %d.%d)  wait %d.%d  %dbit %s%d buf",
             fps10 / 10, fps10 % 10, MLPT_F(MLPT_READ), MLPT_F(MLPT_DECODE), MLPT_F(MLPT_DECLOCK), MLPT_F(MLPT_FREE),
             mlpt.bpp, mlpt.async ? "task " : "", mlpt.bufs);
    snprintf(b, len, "row/%d  eng %d.%d (lock %d.%d)  scale %d.%d  flip %d.%d  all %d.%d  err %d %d %d %d %d %d",
             mlpt.step, MLPT_F(MLPT_DEVELOP), MLPT_F(MLPT_LOCK), MLPT_F(MLPT_SCALE), MLPT_F(MLPT_FLIP), MLPT_F(MLPT_FRAME),
             mlpt.err[0], mlpt.err[1], mlpt.err[2], mlpt.err[3], mlpt.err[4], mlpt.err[5]);
    snprintf(c, len, "dual %d %d (%d %d %d %d %d) /%d lines %d %d  gain %d/%d diff %d",
             mlpt_dual[0], mlpt_dual[1], mlpt_votes[0], mlpt_votes[1], mlpt_votes[2], mlpt_votes[3], mlpt_votes[4],
             mlpt_combine, mlpt_lines[0], mlpt_lines[1], mlpt_method, mlpt_state, mlpt_diff[mlpt_method & 7]);
}

#endif
