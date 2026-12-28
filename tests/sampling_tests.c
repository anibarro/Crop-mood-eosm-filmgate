/* Is the sampling written into the clips (RAWC block: 1x1, 3x1, 3x3) the one the sensor is set to?
 * tests/run.sh pulls the real register set-up and the real labelling code out of crop_rec.c.
 * The sensor side is read back from the registers:
 *   CMOS[5] bit 5 = columns binned 3x;  ADTG 8183 / 8184 = binning on;  ADTG 800C = 2: every 3rd row, 0: all rows */
#include <stdio.h>
#include <stdint.h>
#include <limits.h>
#include "film-formats.h"

static int failures = 0, checks = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

enum { CROP_PRESET_OFF, CROP_PRESET_3K, CROP_PRESET_1X1, CROP_PRESET_1X3, CROP_PRESET_3X3 };
static int crop_preset;
static int crop_preset_ar, crop_preset_1x1_res, crop_preset_1x3_res, crop_preset_3x3_res;
static int patch_active, lv, movie, lv_dispsize;
static const int is_EOSM = 1, is_DIGIC_5 = 1;
static const int reg_cmos5 = 0, reg_cmos7 = 0, CMOS_5_Debug = 0, CMOS_7_Debug = 0;
static struct { int SM, S, resolution_idx, DZ, zoom, fps_mode; } path, * PathDriveMode = &path;
static struct { int binning_x, skipping_x, binning_y, skipping_y, offset_x, offset_y; } raw_capture_info;
struct adtg_new { int dst, reg, val; };
static int is_movie_mode(void) { return movie; }
static int is_720p(void)  { return 0; }
static int is_1080p(void) { return 0; }

#include "crop_rec_sampling_snippets.h"

static void sensor(int * x, int * y)
{
    int cmos_new[15];
    for (int i = 0; i < 15; i++) cmos_new[i] = -1;
    struct adtg_new adtg_new[24] = {{0, 0, 0}};
    set_cmos(cmos_new);
    set_adtg(adtg_new);

    int bin = 0, rows = 0;
    for (int i = 0; i < 24; i++)
    {
        if (adtg_new[i].reg == 0x8183 && adtg_new[i].val) bin = 1;
        if (adtg_new[i].reg == 0x800C) rows = adtg_new[i].val;
    }
    CHECK(cmos_new[5] == -1 || bin == !!(cmos_new[5] & 0x20), "preset %d (%d/%d/%d ar %d): CMOS and ADTG binning disagree",
          crop_preset, crop_preset_1x1_res, crop_preset_1x3_res, crop_preset_3x3_res, crop_preset_ar);
    CHECK(cmos_new[5] != -1, "preset %d (%d/%d/%d ar %d): the sensor columns are not set",
          crop_preset, crop_preset_1x1_res, crop_preset_1x3_res, crop_preset_3x3_res, crop_preset_ar);
    *x = bin ? 3 : 1;
    *y = rows + 1;
}

static void check_label(const char * what)
{
    int x, y;
    sensor(&x, &y);
    raw_capture_info.binning_x = raw_capture_info.binning_y = raw_capture_info.skipping_x = raw_capture_info.skipping_y = 99;
    CHECK(crop_rec_apply_sampling() == 1, "%s: not labelled", what);
    int lx = raw_capture_info.binning_x + raw_capture_info.skipping_x, ly = raw_capture_info.binning_y + raw_capture_info.skipping_y;
    CHECK(lx == x && ly == y, "%s: labelled %dx%d, the sensor is set to %dx%d", what, lx, ly, x, y);
}

int main(void)
{
    char what[80];
    patch_active = lv = movie = 1;
    lv_dispsize = path.zoom = 5;

    /* 1. every resolution and aspect ratio the menus and saved settings can select (3x3: also 48 fps) */
    for (int ar = 0; ar <= 4; ar++)
    {
        crop_preset_ar = ar;
        for (int r = 0; r <= 15; r++)
        {
            crop_preset = CROP_PRESET_1X1; crop_preset_1x1_res = r;
            snprintf(what, sizeof(what), "1x1 resolution %d, aspect %d", r, ar);
            check_label(what);
        }
        for (int r = 0; r <= 5; r++)
        {
            crop_preset = CROP_PRESET_1X3; crop_preset_1x3_res = r;
            snprintf(what, sizeof(what), "1x3 resolution %d, aspect %d", r, ar);
            check_label(what);
        }
        for (int r = 0; r <= 2; r++)
        {
            crop_preset = CROP_PRESET_3X3; crop_preset_3x3_res = r;
            snprintf(what, sizeof(what), "3x3 resolution %d, aspect %d", r, ar);
            check_label(what);
        }
    }

    /* 2. every frame of every film format: the label's stretch is the readout's */
    for (int i = 1; i < FILM_FRAME_COUNT; i++)
    {
        int ro = film_frames[i].readout;
        const char * m = film_frames[i].mode;       /* "1x3 ...", "3x3 ...", "1:1 ..." */
        crop_preset = m[0] == '3' ? CROP_PRESET_3X3 : m[2] == '3' ? CROP_PRESET_1X3 : CROP_PRESET_1X1;
        crop_rec_apply_sampling();
        int x = raw_capture_info.binning_x + raw_capture_info.skipping_x, y = raw_capture_info.binning_y + raw_capture_info.skipping_y;
        CHECK(x == film_readouts[ro].bin_x * y, "%s: labelled %dx%d", film_frames[i].name, x, y);
    }

    /* 3. where the sensor hooks do nothing (no preset installed, no Live View, photo mode, x1, x10), nor does the label */
    crop_preset = CROP_PRESET_1X3;
    for (int s = 0; s < 5; s++)
    {
        patch_active = s != 0; lv = s != 1; movie = s != 2;
        lv_dispsize = path.zoom = s == 3 ? 1 : s == 4 ? 10 : 5;
        raw_capture_info.binning_x = 42;
        CHECK(crop_rec_apply_sampling() == 0 && raw_capture_info.binning_x == 42, "state %d: Canon's readout labelled as a preset", s);
    }

    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
