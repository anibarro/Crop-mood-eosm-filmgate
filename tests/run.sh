#!/bin/sh
# Runs the computer-side tests.  Needs only gcc and python3.   Usage:  sh tests/run.sh
# Nothing here touches the camera build; it only compiles copies of the pure logic.
set -e
cd "$(dirname "$0")/.."
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
CF="-std=gnu99 -Wall -Wextra -Werror -Isrc -I$OUT"
CR=modules/crop_rec/crop_rec.c

# 1. copy the real pieces out of crop_rec.c
{
  python3 tests/extract.py $CR block    "static const struct setting_range crop_settings[]"
  python3 tests/extract.py $CR line     "#define CROP_SETTINGS_VERSION"
  python3 tests/extract.py $CR line     "static const int slim_info_order[]"
  python3 tests/extract.py $CR function slim_info_value_ok
  python3 tests/extract.py $CR line     "static const int slim_set_order[]"
  python3 tests/extract.py $CR function slim_set_value_ok
  python3 tests/extract.py $CR function crop_settings_load
  python3 tests/extract.py $CR function slim_film_frame_get
  python3 tests/extract.py $CR function slim_film_frame_set
} > "$OUT/crop_rec_snippets.h"
# the Film Format / Standard menu logic (tests/menu_tests.c)
{
  python3 tests/extract.py $CR function slim_film_frame_get
  python3 tests/extract.py $CR function slim_film_frame_set
  python3 tests/extract.py $CR function slim_video_standard
  python3 tests/extract.py $CR function slim_film_menu_readout
  python3 tests/extract.py $CR function slim_film_sync
  python3 tests/extract.py $CR function slim_1x1_resolve
  python3 tests/extract.py $CR function slim_film_frame_height
  python3 tests/extract.py $CR function a35_48_rows
  python3 tests/extract.py $CR function slim_line_clocks
  python3 tests/extract.py $CR function slim_readout_x10
  python3 tests/extract.py $CR function slim_crop_fps_mask
} > "$OUT/crop_rec_menu_snippets.h"
python3 tests/extract.py $CR function slim_film_apply > "$OUT/crop_rec_apply_snippet.h"
{
  python3 tests/extract.py $CR line     "#define STD_FPS_TIGHT_CLOCKS"
  python3 tests/extract.py $CR function std_fps_shown_x100
  python3 tests/extract.py $CR function std_fps_snap
} > "$OUT/crop_rec_fps_snippet.h"
# the sensor sampling set-up and the label of the clips (tests/sampling_tests.c)
{
  grep -E '^#define (AR_[0-9_]+|CROP_[A-Za-z0-9_]+|Anam_[A-Za-z]+|High_FPS|mv1080|mv1080_3_2) +\((crop_preset_ar|crop_preset_1x[13]_res|crop_preset_3x3_res) ==' $CR
  python3 tests/extract.py $CR function is_supported_mode
  python3 tests/extract.py $CR function crop_rec_apply_sampling
  echo "static void set_cmos(int * cmos_new) {"
  sed -n '/cmos_new\[5\] used for vertical offset/,/menu overrides/p' $CR | sed '$d'
  echo "}"
  echo "static void set_adtg(struct adtg_new * adtg_new) {"
  sed -n '/ADTG2\[0x800C\] = 2: vertical/,/PowerSaveTiming & ReadOutTiming/p' $CR | sed '$d'
  echo "}"
} > "$OUT/crop_rec_sampling_snippets.h"

# the player's engine set-up (tests/player_tests.c)
ME=modules/mlv_play/mlp_engine.h
{
  grep -E '^#define (MLPE_TILE_[A-Z_]+|MLPE_HL\(hi, lo\)) ' $ME
  python3 tests/extract.py $ME block    "struct mlpe_state"
  echo "static struct mlpe_state mlpe;"
  python3 tests/extract.py $ME function mlpe_free_lists
  python3 tests/extract.py $ME function mlpe_free_geometry
  python3 tests/extract.py $ME function mlpe_setup_geometry
} > "$OUT/mlp_geometry_snippet.h"

python3 tests/extract.py src/raw.h block "struct raw_pixblock" > "$OUT/raw_pixblock.h"

# 2. structure check: the film table exists once, in src/film-formats.h only
if grep -n '"Super 8 Actual"\|"A35 Anamorphic 2x"' modules/crop_rec/crop_rec.c modules/mlv_lite/mlv_lite.c; then
  echo "FAIL: a film table is duplicated in a module"; exit 1
fi

# 3. build and run
for t in film settings menu gain ltc fps anim player sampling lj92; do
  echo "== $t"
  extra=
  if [ $t = lj92 ]; then      # ML's LJ92 decoder, as it is (not our warnings)
    gcc -std=gnu99 -w -c -o "$OUT/dec.o" modules/mlv_rec/lj92.c; extra="$OUT/dec.o"
  fi
  gcc $CF -o "$OUT/$t" tests/${t}_tests.c $extra -lm
  "$OUT/$t"
done
echo "ALL TESTS PASSED"
