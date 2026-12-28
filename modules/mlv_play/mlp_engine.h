/*
 * MLP4: RAW -> YUV422 develop on Canon's image engine (EOS M 2.0.2 only).
 *
 * Replays the FourIn3OutDevelopPath job that Canon's Mem1ToYuv runs for a
 * RAW photo (captured by the mlp_probe module, MLP2/MLP3), resized to the
 * clip, on every frame:
 *   lock engine resources (FF42D290) -> configure (FF42CBA4) ->
 *   the three data path selector writes Mem1ToYuv does (FF16F84C) ->
 *   start (FF42C964) -> wait for Write1 (EDMAC 0x14) -> stop -> release.
 *
 * Input:  one frame, 16 bits per pixel (Canon's lossless decoder, hw16)
 *         or ML packed 14-bit. It is repacked into a padded 14-bit buffer
 *         with one dummy row on top (the engine wants the green/blue row
 *         first, like Canon's crop that starts at row 53).
 * Output: UYVY (signed chroma, like the LCD buffer), 288 px per strip,
 *         432 rows per band, pitch 576 bytes per strip.
 *
 * Everything is checked against the ROM first (fingerprints and the ROM
 * register lists); on any mismatch or failure mlv_play keeps its CPU renderer.
 *
 * Generated with Anthropic Claude (see LLM_POLICY.md). GPL-2.0-or-later.
 */

#ifndef _mlp_engine_h_
#define _mlp_engine_h_

#include "mlp_engine_recipe.h"

/* ROM, EOS M 2.0.2 */
#define MLPE_FOD_STATE      0x55458
#define MLPE_FOD_INIT       0xFF42C298
#define MLPE_FOD_UNREG_CBR  0xFF42C468
#define MLPE_FOD_CONFIGURE  0xFF42CBA4
#define MLPE_FOD_START      0xFF42C964
#define MLPE_FOD_STOP       0xFF42C62C
#define MLPE_FOD_LOCK       0xFF42D290
#define MLPE_FOD_RELEASE    0xFF42C5E0

static const struct { uint32_t addr, instr, fnv; } mlpe_fp[] = {
    { MLPE_FOD_INIT,       0xE59F1278, 0x92B57AE8 },
    { MLPE_FOD_UNREG_CBR,  0xE92D401C, 0x0837C718 },
    { MLPE_FOD_CONFIGURE,  0xE92D47FF, 0x7082235A },
    { MLPE_FOD_START,      0xE92D4010, 0xBE34D1FD },
    { MLPE_FOD_STOP,       0xE92D4038, 0x36FA9AC0 },
    { 0xFF2C5848,          0xE92D47F0, 0xA084D703 },   /* CreateResLockEntry */
    { MLPE_FOD_LOCK,       0xE92D403E, 0x1631BADC },
    { MLPE_FOD_RELEASE,    0xE92D403E, 0x4CDDE706 },
};

/* args layout, word offsets */
#define MLPE_A_LIST8     2
#define MLPE_A_LIST12    3
#define MLPE_A_LIST16    4
#define MLPE_A_LIST20    5
#define MLPE_A_LIST24    6
#define MLPE_A_LIST28    7
#define MLPE_A_LIST32    8
#define MLPE_A_PPR       9
#define MLPE_A_OBINTEG   10
#define MLPE_A_C0F21000  11
#define MLPE_A_LUCKY     12
#define MLPE_A_LUCKY_EN  13
#define MLPE_A_RD1_ADDR  18
#define MLPE_A_RD1_OFF   19
#define MLPE_A_RD2_ADDR  24
#define MLPE_A_RD2_OFF   25
#define MLPE_A_WR1_ADDR  42
#define MLPE_A_WR1_OFF   43

/* tiling of the captured job */
#define MLPE_TILE_IN_XA   630   /* bytes: 360 px */
#define MLPE_TILE_IN_XB   588   /* bytes: 336 px (last strip) */
#define MLPE_TILE_IN_ROWS 458
#define MLPE_TILE_OUT_X   576   /* bytes: 288 px */
#define MLPE_TILE_OUT_ROWS 432
#define MLPE_STRIP_STEP   504   /* bytes: 288 px */
#define MLPE_RD2_SIZE     (512 * 192)

#define MLPE_HL(hi, lo) ((((uint32_t)(hi)) << 16) | ((uint32_t)(lo) & 0xFFFF))

#include "mlp_stat.h"
#include "mlp_skip.h"
#include "mlp_level.h"

struct mlpe_state
{
    int ok;                 /* 1 = usable, -1 = disabled after a failure */
    void *lock;
    uint32_t args[MLP3_ARGS_WORDS];
    uint32_t *rd2;
    /* geometry */
    int dec;                /* MLP5c: 2 = the engine works on a half size picture (output coordinates = clip / 2) */
    int w, h, direct;       /* clip; direct = bit depth the engine reads the frame in place at (0: padded 14-bit copy) */
    uint32_t bad_direct;    /* MLP4g: bit depths whose in-place mode failed (bit n = n bpp) */
    int strips, bands;
    int step;               /* every step-th row of the clip is developed (mlp_skip.h) */
    int bad_step;           /* the row step failed: not used again */
    int shown_rows;         /* rows of the clip in the valid part, 0: valid_h * dec */
    uint32_t out_size;
    uint8_t *edge;          /* 4 rows, for mlps_fill_edges */
    int edge_size;
    int in_w, in_h, in_pitch;
    uint8_t *in;
    uint32_t *out;
    int out_w, out_h, out_pitch;
    int valid_w, valid_h;   /* MLP7b: output pixels made from real clip pixels (the rest read past the frame) */
    uint32_t *l8, *l28, *l32;
    /* last frame */
};

static struct mlpe_state mlpe;
/* MLP5b: the LJ92 decoder (reader task) and the engine job (render task) use the same
 * C0F37xxx block (our data path writes); running both at once made the job time out */
static struct semaphore *mlp_hw_sem = NULL;
static int mlpe_timeouts = 0;      /* consecutive */
static uint32_t mlpe_ppr[128], mlpe_obi[98];
static int mlpe_gain_state = 0;          /* 0 not checked, 1 checked, 2 frame too dark to tell: a guess */
static int mlpe_gain_method = 0;
static int mlpe_gain_black = -1, mlpe_gain_white = -1;
static int mlpe_gain_tables = -1;        /* what the RAM tables hold now (method; 0 = default) */
static int mlpe_gain_wait = 0;           /* after a guess: paused redraws until the next try */
static int mlpe_gain_wait_next = 1;
static struct { int black, white, method; } mlpe_gain_known[8];  /* levels that were checked (method 0: free) */
static int mlpe_gain_known_n = 0;

static int mlpe_gain_tables_g = 0;

static uint32_t mlpe_fnv(const void *p, uint32_t n)
{
    uint32_t h = 0x811C9DC5;
    const uint8_t *b = p;
    for (uint32_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x01000193; }
    return h;
}

static uint32_t mlpe_shadow_base(void)
{
    if (MEM(0xFF2C1730) != 0xE59F1120 || MEM(0xFF2C1858) != 0x0004C330) return 0;
    uint32_t b = MEM(0x4C330 + 8);
    if (b & 0x3FFFF) return 0;
    return b;
}

static void mlpe_disable(void)
{
    mlpe.ok = -1;
}

static uint32_t *mlpe_list_copy(const uint32_t *src, int pairs)
{
    uint32_t *l = malloc(pairs * 8 + 4);
    if (!l) return NULL;
    memcpy(l, src, pairs * 8 + 4);
    l[pairs * 2] = 0xFFFFFFFF;
    return l;
}

static void mlpe_list_set(uint32_t *l, uint32_t reg, uint32_t val)
{
    for (int i = 0; l[i] != 0xFFFFFFFF; i += 2)
        if (l[i] == reg) l[i + 1] = val;
}

/* once per playback; returns 1 if the engine can be used */
static int mlpe_init(void)
{
    if (mlpe.ok) return mlpe.ok > 0;

    if (!is_camera("EOSM", "2.0.2")) { mlpe_disable(); return 0; }
    for (uint32_t i = 0; i < COUNT(mlpe_fp); i++)
    {
        if (MEM(mlpe_fp[i].addr) != mlpe_fp[i].instr || mlpe_fnv((void *) mlpe_fp[i].addr, 64) != mlpe_fp[i].fnv)
        {
            mlpe_disable();
            return 0;
        }
    }
    if (mlpe_fnv((void *) MLP3_LIST8_ROM,  MLP3_LIST8_PAIRS  * 8 + 4) != MLP3_LIST8_FNV ||
        mlpe_fnv((void *) MLP3_LIST16_ROM, MLP3_LIST16_PAIRS * 8 + 4) != MLP3_LIST16_FNV ||
        mlpe_fnv((void *) MLP3_LIST20_ROM, MLP3_LIST20_PAIRS * 8 + 4) != MLP3_LIST20_FNV)
    {
        mlpe_disable();
        return 0;
    }
    if (!mlpe_shadow_base()) { mlpe_disable(); return 0; }

    if (!MEM(MLPE_FOD_STATE + 4))
    {
        ((void (*)(void)) MLPE_FOD_INIT)();
    }

    if (!mlpe.lock) mlpe.lock = CreateResLockEntry((uint32_t *) mlp3_args[0], mlp3_args[1]);
    if (!mlpe.lock) { mlpe_disable(); return 0; }

    if (!mlpe.rd2) mlpe.rd2 = fio_malloc(MLPE_RD2_SIZE);
    if (!mlpe.rd2) { mlpe_disable(); return 0; }
    memset(UNCACHEABLE(mlpe.rd2), 0, MLPE_RD2_SIZE);
    /* the table the photo used (saved by the mlp_probe module); zeros otherwise */
    FILE *f = FIO_OpenFile("ML/LOGS/PH_RD2.BIN", O_RDONLY | O_SYNC);
    if (f)
    {
        FIO_ReadFile(f, UNCACHEABLE(mlpe.rd2), MLPE_RD2_SIZE);
        FIO_CloseFile(f);
    }

    memcpy(mlpe.args, mlp3_args, sizeof(mlp3_args));
    mlpe.args[MLPE_A_LIST12]   = (uint32_t) mlp3_list12;
    mlpe.args[MLPE_A_LIST16]   = MLP3_LIST16_ROM;
    mlpe.args[MLPE_A_LIST20]   = MLP3_LIST20_ROM;
    mlpe.args[MLPE_A_LIST24]   = (uint32_t) mlp3_list24;
    mlpe.args[MLPE_A_PPR]      = (uint32_t) mlp3_tab_ppr;
    mlpe.args[MLPE_A_OBINTEG]  = (uint32_t) mlp3_tab_obinteg;
    mlpe.args[MLPE_A_C0F21000] = (uint32_t) mlp3_tab_c0f21000;
    mlpe.args[MLPE_A_LUCKY]    = 0;
    mlpe.args[MLPE_A_LUCKY_EN] = 0;
    mlpe.args[MLPE_A_RD2_ADDR] = (uint32_t) UNCACHEABLE(mlpe.rd2);
    mlpe.args[MLPE_A_RD2_OFF]  = 0;
    mlpe.args[MLPE_A_WR1_OFF]  = 0;

    mlpe.ok = 1;
    return 1;
}

static void mlpe_free_lists(void)
{
    if (mlpe.in)  { fio_free(mlpe.in);  mlpe.in = NULL; }
    if (mlpe.l8)  { free(mlpe.l8);  mlpe.l8 = NULL; }
    if (mlpe.l28) { free(mlpe.l28); mlpe.l28 = NULL; }
    if (mlpe.l32) { free(mlpe.l32); mlpe.l32 = NULL; }
    mlpe.w = mlpe.h = 0;
}

static void mlpe_free_geometry(void)
{
    mlpe_free_lists();
    if (mlpe.out) { fio_free(mlpe.out); mlpe.out = NULL; }
    mlpe.out_size = 0;
}

static void mlpe_shutdown(void)
{
    mlpe_free_geometry();
    if (mlpe.edge) { free(mlpe.edge); mlpe.edge = NULL; mlpe.edge_size = 0; }
    mlpe.bad_step = 0;
    if (mlpe.rd2) { fio_free(mlpe.rd2); mlpe.rd2 = NULL; }
    /* the lock entry is kept by Canon's resource manager; nothing to free here */
    /* MLP5b: also after a failure, so one bad clip does not turn the engine off for the next ones */
    mlpe.ok = 0;
    mlpe_timeouts = 0;
    mlpe_gain_tables = -1;
}

/* tiling for a clip of w x h; returns 0 if it does not fit.
 * direct: no input buffer, Rd1 reads the 14-bit frame (pitch w * 14 / 8) in place
 * step: (direct) reads every step-th row, h is what is left then */
static int mlpe_setup_geometry(int w, int h, int direct, int step)
{
    /* MLP4g: input bit depth; the unpack block mode C0F08074 uses the same codes as
     * raw_twk's DSUNPACK/PACK16 modes (10: 0x000, 12: 0x010, 14: 0x020, 16: 0x120);
     * the photo recipe has 0x020 (14-bit), Canon's small develop recipe 0x120 (16-bit). */
    int bpp = direct ? direct : 14;
    int unpack_mode = bpp == 10 ? 0x000 : bpp == 12 ? 0x010 : bpp == 16 ? 0x120 : 0x020;
    int XA = 360 * bpp / 8, XB = 336 * bpp / 8, STEP = 288 * bpp / 8;
    if (mlpe.w == w && mlpe.h == h && mlpe.direct == direct && mlpe.step == step && mlpe.out) return 1;
    mlpe_free_lists();

    /* strips of 288 output px (rounded to nearest), bands of 432 output rows (rounded up) */
    int strips = (w + 143) / 288;
    int bands  = (h + 1 + MLPE_TILE_OUT_ROWS - 1) / MLPE_TILE_OUT_ROWS;
    if (strips < 1 || strips > 18 || bands < 1 || bands > 8) return 0;

    int in_w = MAX(w, 288 * strips + 48);
    in_w = (in_w + 31) & ~31;
    int in_h = MAX(h + 1, MLPE_TILE_OUT_ROWS * bands + (MLPE_TILE_IN_ROWS - MLPE_TILE_OUT_ROWS)) + 2;
    int pitch = direct ? w * bpp / 8 * step : in_w * 14 / 8;

    mlpe.in  = direct ? NULL : fio_malloc(pitch * in_h);
    mlpe.out_w = 288 * strips;
    mlpe.out_h = MLPE_TILE_OUT_ROWS * bands;
    mlpe.out_pitch = MLPE_TILE_OUT_X * strips;
    uint32_t out_size = mlpe.out_pitch * mlpe.out_h;
    if (mlpe.out && mlpe.out_size != out_size) { fio_free(mlpe.out); mlpe.out = NULL; }
    if (!mlpe.out) mlpe.out = fio_malloc(out_size);
    mlpe.out_size = mlpe.out ? out_size : 0;
    mlpe.l8  = mlpe_list_copy((const uint32_t *) MLP3_LIST8_ROM, MLP3_LIST8_PAIRS);
    mlpe.l28 = mlpe_list_copy(mlp3_list28, (COUNT(mlp3_list28) - 1) / 2);
    mlpe.l32 = mlpe_list_copy(mlp3_list32, (COUNT(mlp3_list32) - 1) / 2);
    if ((!direct && !mlpe.in) || !mlpe.out || !mlpe.l8 || !mlpe.l28 || !mlpe.l32)
    {
        mlpe_free_geometry();
        return 0;
    }
    /* padding stays zero (below black: shows as black) */
    if (mlpe.in) memset(UNCACHEABLE(mlpe.in), 0, pitch * in_h);

    /* same register edits as MLP3 test C (1728x864 out from 1824x960 in, verified on camera) */
    int xn = strips - 1, yn = bands - 1;
    uint32_t *l8 = mlpe.l8;
    int out_pitch = mlpe.out_pitch;
    mlpe_list_set(l8, 0xC0F08554, MLPE_HL(in_h, in_w));
    mlpe_list_set(l8, 0xC0F08590, MLPE_HL(yn, xn));
    mlpe_list_set(l8, 0xC0F0D010, MLPE_HL(yn, xn));
    mlpe_list_set(l8, 0xC0F0D098, xn);
    mlpe_list_set(l8, 0xC0F2E114, MLPE_HL(yn, xn));
    mlpe_list_set(l8, 0xC0F2E610, mlpe.out_w - 1);
    mlpe_list_set(l8, 0xC0F1A00C, MLPE_HL(mlpe.out_h - 1, mlpe.out_w - 1));
    mlpe_list_set(l8, 0xC0F04F10, xn);
    /* Rd1 (EDMAC 0x1A) */
    mlpe_list_set(l8, 0xC0F26A0C, MLPE_HL(yn, xn));
    mlpe_list_set(l8, 0xC0F08074, unpack_mode);
    mlpe_list_set(l8, 0xC0F26A10, MLPE_HL(MLPE_TILE_IN_ROWS - 1, XB));
    mlpe_list_set(l8, 0xC0F26A14, MLPE_HL(MLPE_TILE_IN_ROWS - 1, XA));
    mlpe_list_set(l8, 0xC0F26A18, pitch - XB);
    mlpe_list_set(l8, 0xC0F26A1C, STEP - XA - (MLPE_TILE_IN_ROWS - 1) * pitch);
    mlpe_list_set(l8, 0xC0F26A20, pitch - XA);
    mlpe_list_set(l8, 0xC0F26A24, STEP - XA - (MLPE_TILE_IN_ROWS - 1) * pitch);
    mlpe_list_set(l8, 0xC0F26A28, -(MLPE_TILE_IN_ROWS - MLPE_TILE_OUT_ROWS - 1) * pitch - XB - STEP * xn);
    /* Wr1 (EDMAC 0x14) */
    mlpe_list_set(l8, 0xC0F2640C, MLPE_HL(yn, xn));
    mlpe_list_set(l8, 0xC0F26418, out_pitch - MLPE_TILE_OUT_X);
    mlpe_list_set(l8, 0xC0F2641C, -(MLPE_TILE_OUT_ROWS - 1) * out_pitch);
    mlpe_list_set(l8, 0xC0F26420, out_pitch - MLPE_TILE_OUT_X);
    mlpe_list_set(l8, 0xC0F26424, -(MLPE_TILE_OUT_ROWS - 1) * out_pitch);
    mlpe_list_set(mlpe.l28, 0xC0F2E610, MLPE_HL(mlpe.out_h - 1, mlpe.out_w - 1));
    mlpe_list_set(mlpe.l32, 0xC0F0854C, MLPE_HL(in_h / 2, (in_w + 24) / 2));

    mlpe.args[MLPE_A_LIST8]    = (uint32_t) mlpe.l8;
    mlpe.args[MLPE_A_LIST28]   = (uint32_t) mlpe.l28;
    mlpe.args[MLPE_A_LIST32]   = (uint32_t) mlpe.l32;
    mlpe.args[MLPE_A_RD1_ADDR] = mlpe.in ? (uint32_t) UNCACHEABLE(mlpe.in) : 0;   /* direct: set per frame */
    mlpe.args[MLPE_A_RD1_OFF]  = 0;
    mlpe.args[MLPE_A_WR1_ADDR] = (uint32_t) UNCACHEABLE(mlpe.out);

    mlpe.w = w; mlpe.h = h; mlpe.direct = direct; mlpe.step = step;
    mlpe.strips = strips; mlpe.bands = bands;
    mlpe.in_w = in_w; mlpe.in_h = in_h; mlpe.in_pitch = pitch;
    return 1;
}

/* 8 pixels -> ML/Canon 14-bit packed block (7 16-bit words) */
static inline void mlpe_pack8(struct raw_pixblock *p, const uint16_t *v, int shift)
{
    uint32_t a = v[0] >> shift, b = v[1] >> shift, c = v[2] >> shift, d = v[3] >> shift;
    uint32_t e = v[4] >> shift, f = v[5] >> shift, g = v[6] >> shift, h = v[7] >> shift;
    uint16_t *o = (uint16_t *) p;
    /* same bit layout as struct raw_pixblock (src/raw.h) */
    o[0] = (a << 2) | (b >> 12);
    o[1] = ((b & 0xFFF) << 4) | (c >> 10);
    o[2] = ((c & 0x3FF) << 6) | (d >> 8);
    o[3] = ((d & 0xFF) << 8) | (e >> 6);
    o[4] = ((e & 0x3F) << 10) | (f >> 4);
    o[5] = ((f & 0xF) << 12) | (g >> 2);
    o[6] = ((g & 0x3) << 14) | h;
}

/* MLP4f: clips that do not use the full 14-bit range (mlv_lite's reduced bit depth lossless modes lower
 * the white level, e.g. 3817) need a gain: see mlp_level.h */
#define MLPE_REF_WHITE 16200
static int mlpe_needs_gain(int black14, int white14)
{
    return white14 > black14 && white14 < 12000;
}
/* frame -> padded engine input; bpp 16 (values in the top bits) or 14 packed */
static int mlpe_fill_input(const void *frame, int w, int h, int bpp)
{
    uint8_t *dst = CACHEABLE(mlpe.in) + mlpe.in_pitch;   /* row 0 stays dummy */
    if (bpp == 16)
    {
        const uint16_t *src = CACHEABLE(frame);
        int blocks = w / 8;
        for (int y = 0; y < h; y++)
        {
            struct raw_pixblock *p = (struct raw_pixblock *) (dst + y * mlpe.in_pitch);
            const uint16_t *s = src + y * w;
            for (int k = 0; k < blocks; k++, s += 8)
                mlpe_pack8(p + k, s, 2);
        }
    }
    else if (bpp == 12)
    {
        /* ML 12-bit packed: MSB-first bit stream in 16-bit words, 8 px in 6 words; << 2 to 14 bits */
        const uint16_t *src = CACHEABLE(frame);
        int blocks = w / 8;
        int row_words = w * 12 / 16;
        for (int y = 0; y < h; y++)
        {
            uint16_t *o = (uint16_t *)(dst + y * mlpe.in_pitch);
            const uint16_t *i = src + y * row_words;
            for (int k = 0; k < blocks; k++, i += 6, o += 7)
            {
                uint32_t w0 = i[0], w1 = i[1], w2 = i[2], w3 = i[3], w4 = i[4], w5 = i[5];
                uint32_t a = (w0 >> 4) << 2;
                uint32_t b = (((w0 & 0xF) << 8) | (w1 >> 8)) << 2;
                uint32_t c = (((w1 & 0xFF) << 4) | (w2 >> 12)) << 2;
                uint32_t d = (w2 & 0xFFF) << 2;
                uint32_t e = (w3 >> 4) << 2;
                uint32_t f = (((w3 & 0xF) << 8) | (w4 >> 8)) << 2;
                uint32_t g = (((w4 & 0xFF) << 4) | (w5 >> 12)) << 2;
                uint32_t hh = (w5 & 0xFFF) << 2;
                o[0] = (a << 2) | (b >> 12);
                o[1] = ((b & 0xFFF) << 4) | (c >> 10);
                o[2] = ((c & 0x3FF) << 6) | (d >> 8);
                o[3] = ((d & 0xFF) << 8) | (e >> 6);
                o[4] = ((e & 0x3F) << 10) | (f >> 4);
                o[5] = ((f & 0xF) << 12) | (g >> 2);
                o[6] = ((g & 0x3) << 14) | hh;
            }
        }
    }
    else
    {
        return 0;
    }
    /* write back for the engine's DMA */
    sync_caches();
    return 1;
}

/* a small padded 14-bit copy of the frame, for mlpe_check_gain only */
static int mlpe_small_input(const void *frame, int w, int h, int bpp, const uint16_t *lut, int setup)
{
    int step = mlpl_check_step(h);
    int gw = (w / 2) & ~7, gh = (h / (2 * step)) & ~1;
    if (setup)
    {
        if (!mlpe_setup_geometry(gw, gh, 0, step)) return 0;
        mlpe.valid_h = (mlps_shown_rows(h) / (2 * step)) & ~1;
        mlpe.valid_w = MAX((w - 48) / 2, 64) & ~1;
    }
    int rows = MIN(mlpe.valid_h + MLPS_MARGIN + 2, mlpe.in_h - 1);
    int blocks = MIN((mlpe.valid_w + 48 + 7) / 8, mlpe.in_w / 8);
    mlpl_fill_half(CACHEABLE(mlpe.in) + mlpe.in_pitch, mlpe.in_pitch, rows, blocks, CACHEABLE(frame), bpp, w, h, step, lut);
    sync_caches();
    return 1;
}

/* one develop job; returns 1 when Write1 completed */
static int mlpe_short = 0;               /* the last picture had no memory for all its rows */
static int mlpe_job_fast = 0;            /* a short job: wait for it without sleeping */
static int mlpe_job_error = 0;           /* 1: not started (hardware busy), 2: did not finish */

static int mlpe_run_job(void)
{
    int  (*lock)(void *)       = (void *) MLPE_FOD_LOCK;
    int  (*release)(void *)    = (void *) MLPE_FOD_RELEASE;
    void (*configure)(void *)  = (void *) MLPE_FOD_CONFIGURE;
    void (*start)(void *)      = (void *) MLPE_FOD_START;
    void (*stop)(void *)       = (void *) MLPE_FOD_STOP;
    void (*unreg)(int)         = (void *) MLPE_FOD_UNREG_CBR;

    mlpe_job_error = 1;
    if (MEM(MLPE_FOD_STATE) != 0)
    {
        mlpt_fail(MLPX_BUSY);
        return 0;   /* a Canon job is running */
    }
    uint32_t t = mlpt_now();
    if (mlp_hw_sem && take_semaphore(mlp_hw_sem, 500) != 0)
    {
        mlpt_fail(MLPX_LOCK);
        return 0;
    }
    mlpt_add(MLPT_LOCK, t);
    t = mlpt_now();
    for (int i = 0; i < 7; i++) unreg(i);

    if (lock(mlpe.lock) & 1)
    {
        if (mlp_hw_sem) give_semaphore(mlp_hw_sem);
        mlpt_fail(MLPX_BUSY);
        return 0;
    }
    configure(mlpe.args);

    /* Mem1ToYuv's data path selector writes (FF16F84C..FF16F8AC); restored afterwards */
    uint32_t sb = mlpe_shadow_base();
    uint32_t r0 = MEM(sb | 0x37010), r1 = MEM(sb | 0x3702C), r2 = MEM(sb | 0x37074);
    uint32_t path[7] = {
        0xC0F37010, (r0 & ~0x1C0) | 0x80,
        0xC0F3702C, (r1 & ~0x3F) | 0x1,
        0xC0F37074, (r2 & ~0x3F00) | 0xE00,
        0xFFFFFFFF,
    };
    uint32_t old_path[7] = { 0xC0F37010, r0, 0xC0F3702C, r1, 0xC0F37074, r2, 0xFFFFFFFF };
    engio_write(path);

    uint64_t t0 = get_us_clock();
    start(mlpe.args);
    /* 1728x864 took 13.4 ms on camera; give it 300 ms */
    int done = 0;
    /* MLP4e: sleep through most of the job (~13 ms) so the reader task gets the CPU,
     * then poll; msleep has a 10 ms tick, so it can take 20: too long for a short job, which keeps
     * the decoder waiting.  The reader and the decoder run above this task anyway. */
    if (!mlpe_job_fast) msleep(10);
    while (get_us_clock() - t0 < 300000)
    {
        if (edmac_get_state(0x14) != 1) { done = 1; break; }
    }

    stop(mlpe.args);
    engio_write(old_path);
    release(mlpe.lock);
    if (mlp_hw_sem) give_semaphore(mlp_hw_sem);
    mlpt_add(MLPT_DEVELOP, t);
    if (!done) mlpt_fail(MLPX_TIMEOUT);
    mlpe_job_error = done ? 0 : 2;
    return done;
}

/* MLP5d: hardware gain for reduced white level clips, checked on the clip's first frame, in two of the
 * tables the develop job loads every time (configure FF42CBA4):
 *   PPR table -> C0F08D1C (lens shading gain, 16-bit entries, 512 = 1.0), the photo's table x gain
 *   obinteg table -> C0F0E000: the four channel gains at words 21/25/29/33 (0x400 = 1.0)
 * The split of the gain (mlpl_get_split) with the picture closest to the exact one is used. */
static void mlpe_set_tables(int method, int gain_x1000)
{
    if (mlpe_gain_tables == method && (method == 0 || mlpe_gain_tables_g == gain_x1000)) return;
    mlpe_gain_tables_g = gain_x1000;
    memcpy(mlpe_ppr, mlp3_tab_ppr, sizeof(mlpe_ppr));
    memcpy(mlpe_obi, mlp3_tab_obinteg, sizeof(mlpe_obi));
    struct mlpl_split sp;
    if (mlpl_get_split(method, gain_x1000, &sp))
    {
        for (int i = 0; i < 128; i++)
        {
            mlpe_ppr[i] = mlpl_entry(mlpe_ppr[i] & 0xFFFF, sp.shading, sp.max)
                        | mlpl_entry(mlpe_ppr[i] >> 16, sp.shading, sp.max) << 16;
        }
        static const int idx[4] = { 21, 25, 29, 33 };
        for (int i = 0; i < 4; i++) mlpe_obi[idx[i]] = mlpl_entry(mlpe_obi[idx[i]], sp.wb, sp.max);

        /* guesses, used only if the picture is closer with them: C0F0E0F8 is ML's "ISO push" (0x100: one
         * stop) on DIGIC 4; C0F0E100..10C hold 0x800 for each channel, maybe 1.0 */
        if (sp.extra == 1) mlpe_obi[62] |= 0x100;
        if (sp.extra == 2) for (int i = 64; i < 68; i++) mlpe_obi[i] = 0xFFF;
    }
    mlpe.args[MLPE_A_PPR]     = (uint32_t) mlpe_ppr;
    mlpe.args[MLPE_A_OBINTEG] = (uint32_t) mlpe_obi;
    mlpe_gain_tables = method;
    sync_caches();
}

static int mlpe_gain_x1000(int black14, int white14)
{
    return (MLPE_REF_WHITE - black14) * 1000 / (white14 - black14);
}

static void mlpe_measure(struct mlpl_cells *c)
{
    mlpl_measure(c, (const uint8_t *) UNCACHEABLE(mlpe.out), mlpe.out_pitch, mlpe.valid_w, mlpe.valid_h);
}

/* which way to split the gain is right?  Once per clip levels; the CPU works on small copies of this frame */
static void mlpe_check_gain(const void *frame, int w, int h, int bpp, int black14, int white14)
{
    int g = mlpe_gain_x1000(black14, white14);
    mlpe_gain_method = mlpl_first_guess(g);
    mlpe_job_fast = 1;
    for (int m = 0; m <= MLPL_METHODS; m++) mlpt_diff[m] = -1;
    mlpe_gain_state = 2;
    mlpe_gain_wait = mlpe_gain_wait_next;
    mlpe_gain_wait_next = MIN(mlpe_gain_wait_next * 2, 256);

    struct mlpl_cells *c = malloc(2 * sizeof(struct mlpl_cells));      /* [0] exact, [1] this try */
    uint16_t *lut = malloc(16384 * 2);
    if (!c || !lut) goto done;
    for (int v = 0; v < 16384; v++)
    {
        lut[v] = COERCE(black14 + (v - black14) * (MLPE_REF_WHITE - black14) / (white14 - black14), 0, 16383);
    }

    /* the exact picture: levels on the CPU, default tables */
    sync_caches();      /* the frame came by DMA */
    mlpe_set_tables(0, 1000);
    if (!mlpe_small_input(frame, w, h, bpp, lut, 1) || !mlpe_run_job()) goto done;
    mlpe_measure(&c[0]);

    /* without any gain: does it matter on this frame? */
    mlpe_small_input(frame, w, h, bpp, NULL, 0);
    if (!mlpe_run_job()) goto done;
    mlpe_measure(&c[1]);
    int plain = mlpl_difference(&c[0], &c[1]);
    mlpt_diff[0] = plain;
    if (!mlpl_can_tell(plain)) goto done;       /* too dark (lens cap, night) */

    int best = plain;
    for (int k = 0; k <= MLPL_METHODS; k++)
    {
        /* the one that is known to work first; the others only if it does not */
        int m = k ? k : mlpl_first_guess(g);
        if (k && m == mlpl_first_guess(g)) continue;
        mlpe_set_tables(m, g);
        if (!mlpe_run_job()) continue;
        mlpe_measure(&c[1]);
        int diff = mlpl_difference(&c[0], &c[1]);
        mlpt_diff[m] = diff;
        if (diff < best)
        {
            best = diff;
            mlpe_gain_method = m;
            mlpe_gain_state = 1;        /* the closest one is used, even if it is not exact */
        }
        if (mlpl_same(diff, plain, c[0].mean)) break;
    }
    if (mlpe_gain_state == 1)
    {
        int i = mlpe_gain_known_n++ % COUNT(mlpe_gain_known);
        mlpe_gain_known[i].black = black14;
        mlpe_gain_known[i].white = white14;
        mlpe_gain_known[i].method = mlpe_gain_method;
    }
done:
    if (c) free(c);
    if (lut) free(lut);
}

/* after a job: what not to try again if it failed; returns ok */
static int mlpe_job_done(int ok, int direct, int step)
{
    if (!ok)
    {
        if (mlpe_job_error == 1)
        {
            /* the hardware was busy: says nothing about this way of reading the frame */
        }
        else if (step > 1)
        {
            /* the row step does not work: every row again */
            mlpe.bad_step = 1;
        }
        else if (direct && direct != 14)
        {
            /* this in-place mode does not work: use the copy path for this bit depth from now on */
            mlpe.bad_direct |= 1 << direct;
            mlpe_free_geometry();
        }
        else if (++mlpe_timeouts >= 3)
        {
            /* three in a row: give up for this clip (tried again on the next one) */
            mlpe_disable();
        }
    }
    else
    {
        mlpe_timeouts = 0;
    }
    return ok;
}

/* develop one frame into mlpe.out; returns 1 on success
 * lines: screen lines the picture gets while playing (fewer rows may do then), 0: paused, best quality;
 * room: there is memory around the frame (MLPS_HEAD_ROWS, MLPS_TAIL_ROWS) */
static int mlpe_develop(const void *frame, int w, int h, int bpp, int black, int white, int lines, int room)
{
    mlpe_short = 0;
    if (!mlpe_init()) return 0;
    if (bpp != 10 && bpp != 12 && bpp != 14 && bpp != 16) return 0;
    if (w % 8) return 0;
    /* levels on the 14-bit scale */
    int black14 = bpp == 16 ? black >> 2 : bpp == 12 ? black << 2 : bpp == 10 ? black << 4 : black;
    int white14 = bpp == 16 ? white >> 2 : bpp == 12 ? white << 2 : bpp == 10 ? white << 4 : white;
    int needs_gain = mlpe_needs_gain(black14, white14);
    if (needs_gain && (black14 != mlpe_gain_black || white14 != mlpe_gain_white))
    {
        /* new levels: check the hardware gain again */
        mlpe_gain_state = 0;
        mlpe_gain_black = black14; mlpe_gain_white = white14;
        mlpe_gain_wait = 0; mlpe_gain_wait_next = 1;
        for (int i = 0; i < COUNT(mlpe_gain_known); i++)
        {
            if (mlpe_gain_known[i].method && mlpe_gain_known[i].black == black14 && mlpe_gain_known[i].white == white14)
            {
                mlpe_gain_state = 1;
                mlpe_gain_method = mlpe_gain_known[i].method;
            }
        }
    }
    /* MLP5d: the gain is made by the engine, with the split that was found on the first frame.  If that
     * one was too dark to tell, others are looked at when paused, never while playing. */
    if (needs_gain && bpp != 10 && bpp != 12 && w <= 4096 && h <= 3000)
    {
        if (mlpe_gain_state == 2 && lines == 0 && mlpe_gain_wait > 0) mlpe_gain_wait--;
        else if (mlpe_gain_state == 0 || (mlpe_gain_state == 2 && lines == 0))
            mlpe_check_gain(frame, w, h, bpp, black14, white14);
    }
    mlpt_white = white14;
    mlpt_method = needs_gain && mlpe_gain_state ? mlpe_gain_method : 0;
    mlpt_state = needs_gain ? mlpe_gain_state : 0;
    mlpe_set_tables(needs_gain && mlpe_gain_state ? mlpe_gain_method : 0, needs_gain ? mlpe_gain_x1000(black14, white14) : 1000);

    /* MLP4g: every bit depth in place (no CPU copy), unless its in-place mode failed before;
     * then the padded 14-bit copy (12/16 only) */
    int direct = !(mlpe.bad_direct & (1 << bpp)) ? bpp : 0;
    if (!direct && bpp == 10) return 0;

    int step = direct && room && !mlpe.bad_step ? mlps_step(w, h, lines) : 1;
    if (step == 1 && direct && !mlpe_setup_geometry(w, h, direct, 1) && room && !mlpe.bad_step)
    {
        /* no memory for the whole picture (9 MB for 1736x2214): a third of the rows needs a third */
        step = MLPS_STEP;
        mlpe_short = 1;
    }
    if (step > 1)
    {
        int need = 4 * (w * bpp / 8);
        if (mlpe.edge && mlpe.edge_size < need) { free(mlpe.edge); mlpe.edge = NULL; }
        if (!mlpe.edge) { mlpe.edge = malloc(need); mlpe.edge_size = need; }
        if (!mlpe.edge) step = 1;
    }
    int gw = w, gh = step > 1 ? (h / step) & ~1 : h;
    if (!mlpe_setup_geometry(gw, gh, direct, step))
    {
        mlpt_fail(MLPX_MEMORY);
        mlpe_short = 1;
        return 0;
    }
    mlpe_job_fast = gw * gh < 1600000;
    mlpe.dec = 1;

    if (direct)
    {
        /* 14-bit: no copy. Rd1 starts at row 1 (the engine wants a green/blue row first)
         * and column 8 (keeps the address 4-byte aligned: 14 + odd row pitch).
         * It reads past the right edge and the last row; those output pixels are not shown. */
        int row = w * bpp / 8;
        mlpe.args[MLPE_A_RD1_ADDR] = (uint32_t) UNCACHEABLE(frame);
        if (step > 1)
        {
            /* starts above the frame, so that the picture stays where the full size one is */
            mlps_fill_edges((uint8_t *) UNCACHEABLE(frame), row, h, mlpe.edge);
            mlpe.args[MLPE_A_RD1_ADDR] += (MLPS_FIRST - 1) * row;
        }
        mlpe.args[MLPE_A_RD1_OFF]  = row + ((row & 3) ? bpp : 0);   /* + 8 px keeps 4-byte alignment */
    }
    else if (!mlpe_fill_input(frame, w, h, bpp))
    {
        return 0;
    }

    /* MLP7b: the engine's filters need input around each output pixel: a strip of
     * 288 output px reads 336..360 input px, a band of 432 rows reads 458 rows.
     * The last output columns and rows therefore come from beyond the clip (the next
     * row's start, or whatever follows the frame): magenta edges. Show only the part
     * made from real pixels; in place, Rd1 also starts 1 row and maybe 8 px in. */
    {
        int col0 = 0;
        if (direct)
        {
            int row = gw * direct / 8;
            col0 = (row & 3) ? 8 : 0;
        }
        mlpe.valid_w = MAX(gw - col0 - (MLPE_TILE_IN_XB * 8 / 14 - 288), 64) & ~1;
        mlpe.valid_h = MAX(gh - 1 - (MLPE_TILE_IN_ROWS - MLPE_TILE_OUT_ROWS), 32) & ~1;
        mlpe.shown_rows = 0;
        if (step > 1)
        {
            mlpe.shown_rows = mlps_shown_rows(h);       /* the same rows as without the step */
            mlpe.valid_h = (mlpe.shown_rows / step) & ~1;
        }
    }

    return mlpe_job_done(mlpe_run_job(), direct, step);
}

#endif
