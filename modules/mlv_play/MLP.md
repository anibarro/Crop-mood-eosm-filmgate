# MLP: faster mlv_play on the EOS M

Goal: play MLV files on the camera much faster by using Canon's image
hardware (and ML's own EDMAC/engine access) instead of the ARM CPU, EOS M
2.0.2 first.

## Where the time goes (before MLP)

Per frame, mlv_play's reader task and render task do:

| Stage | Before MLP | Runs on |
| --- | --- | --- |
| Read the VIDF block from the card | `FIO_ReadFile` (three small reads + seek + frame) | card DMA |
| LJ92 decompression (compressed clips) | Canon's lossless decoder (`silent.mo`, `lossless_decompress_raw`) | image engine |
| RAW -> YUV for the LCD | `raw_preview_fast_ex` in the core: per-pixel bitfield unpack, gamma tables rebuilt with `raw_to_ev` every frame | CPU |

The core preview only accepts 14-bit data, so uncompressed 10/12-bit clips
were not drawn at all unless `raw_twk.mo` was loaded.

HARDWARE-MERGE.md (livecomp) measured that Canon's engine runs free and
exact when Live View is not running. In playback Live View is off, so
engine jobs are usable here.

## MLP1 (this build)

1. **Timing.** Read, decode, wait-for-buffer and render times per frame,
   shown as a third info line and written to `ML/LOGS/MLP.LOG`: one line
   per complete pass of a clip, and one when you leave playback.
2. **Hardware unpack.** For LJ92 clips Canon's decoder is asked for 16-bit
   output (the flag `raw_twk` used on the 5D3). The engine then writes plain
   16-bit pixels, and the CPU no longer unpacks bit fields.
3. **New renderer** (`mlp_render.h`). It handles 10/12/14-bit packed and 16-bit data.
   Gamma curves are built once per black/white level and the
   column positions once per geometry. The source frame is read through the
   cache after one D-cache clean/invalidate, and the YUV lines are written
   back after rendering. Same picture as the core preview: RGGB cell per two
   display pixels, white balance 2/1/2, 10 EV with gamma 2, Rec.601.

The colour button in the playback menu (SET in playback) now cycles
`color`, `fast`, `color14`, `fast14`. The `14` variants use the old 14-bit
packed decoder output, so the hardware unpack can be compared on the same clip.

`raw_twk.mo`, if loaded, still takes over rendering as before.

### Log line

```
MLP1 <file> <w>x<h> <bpp>bpp[ LJ92] out<16|14|bpp> ren<1 MLP|2 raw_twk|0 core> q<0 color|1 fast> exact<0|1>
 | read <frames> fr <avg> ms avg <max> max <kB> kB/fr | dec <avg> ms avg <max> max
 | wait <avg> ms avg | shown <n> fr render <avg> ms avg <max> max | <fps> fps
```

- `read` high and `wait` near 0: the card is the bottleneck.
- `wait` high: the renderer is the bottleneck (the reader waits for a free
  buffer).
- `dec`: time in Canon's decoder.

## Camera test (MLP1)

Use playback mode `all` (not `exact`), so frames are not dropped on purpose.

1. Copy `mlv_play.mo` to `ML/modules/` (keep `silent.mo` for LJ92 clips).
2. Play to the end of each clip, in this order:
   a. an LJ92 (compressed) clip with `color` (hardware 16-bit unpack)
   b. the same clip with `color14` (old 14-bit output)
   c. the same clip with `fast`
   d. an uncompressed 14-bit clip, and, if you have them, uncompressed 10/12-bit clips
3. Send `ML/LOGS/MLP.LOG` and note whether each picture looked right
   (colours, brightness, no stripes or garbage). A photo of the LCD helps.

## Next steps (depend on MLP1 numbers)

- Render-bound: move debayer/scaling into Canon's engine. Candidates are
  the RAW develop path that produces the JPEG/YUV of a still from
  memory, or the YUV resizer used by playback zoom. Finding them needs the
  EOS M 2.0.2 ROM (ROM1.BIN) to locate and fingerprint the routines, as was
  done for livecomp.
- Read-bound: one read per VIDF block instead of header + seek + data
  reads. Another option is to let the decoder read straight from the block
  buffer. Card speed itself is fixed (sd_clock helps).
- Uncompressed clips: engine unpack (DSUNPACK -> PACK16, as `raw_twk` does on
  the 5D3), once the EOS M register set and free channels are confirmed.

## ROM findings (EOS M 2.0.2, ROM1 at 0xFF000000)

Canon's still develop (RAW in memory -> YUV) runs on the engine through
`./DevelopPath/FourIn3OutDevelopPath.c`. This is the same driver family as
`DecodeLosslessRawPath` and `TwoInTwoOutJpegPath`, which ML already drives
from `silent/lossless.c`.

| Address | Function (from its log strings) |
| --- | --- |
| FF42C3C0 | RegisterFourIn3OutDevelopPathCompleteCBR(id, cbr, arg) (ids 0, 1, 4) |
| FF42C468 | UnregisterFourIn3OutDevelopPathCompleteCBR |
| FF42D430 | GetPathResources (locks the engine resources) |
| FF42D58C | start |
| FF42D5C4 | stop |
| FF42C5D0 / FF42C5E0 | release / UnLockEngineResources |
| FF42CBA4 | programs the EDMACs: RD1..RD4 in, WR1..WR3 out, PPR tables, obinteg (C0F0E000), C0F1A000, Lucky (C0F20000/C0F21000) |
| 0x55458 | driver state (RAM) |

Callers: `Exe SmallMem1ToYuv` (FF16F0C0) and `Exec Mem1ToYuv` (FF16F4F0) in
the still develop sequence. Both first look up Canon's develop parameter
objects `JPEG_OBWB`, `LUCKY_ANGEL`, `CORRECT_DATA`, `VARIABLE_DATA` (and
`ENABLE_FLAG`, `LUCKY` for Mem1ToYuv), then call GetPathResources -> register
CBR -> start. `SmallMem1ToYuv` is the reduced-size develop (quick review
size), which is what a player needs: debayer + colour + downscale in one engine pass.

Other paths found, possibly useful for scaling YUV after a CPU or engine
step: `EekoResizeLittleYuvPath`, `EekoFilteringResizePath`,
`EekoResizeYuvPathCore`, `DecodeJpegToResizeYuvPath`. Ruled out:
`VramDevelopPath` (FF3FCFD8) is Live View's display path (VramDianaDev),
and `TwoInOneOutDevelopPath` (state 0x54F0C) is the two-input engine family
that livecomp's max job belongs to.

### Plan for the engine develop

- MLP2 (probe): a module that hooks the FourIn3Out calls (fingerprinted, as
  in livecomp). It logs and dumps the argument block, the engio command
  lists and the parameter objects while the camera develops one normal RAW
  photo. Nothing is driven yet, so it is low risk.
- MLP3: replay that recipe from mlv_play with the MLV frame as RD1 (geometry
  and black/white adjusted, reduced output size), output written into a YUV
  buffer and copied (EDMAC) to the LCD buffer. Fall back to the MLP1 renderer
  on any refusal.

### MLP2 probe (modules/mlp_probe, mlpprobe.mo)

Build: `make -C modules/mlp_probe CONFIG_QEMU=n`. EOS M 2.0.2 only: the camera and
the first 64 bytes of every hooked routine (FNV-1a) are checked before
anything is hooked.

While armed it hooks FF42D430 (GetPathResources), FF42D58C (start),
FF42CB5C (Write1 complete) and FF2C19AC (`_engio_write`). The hooks only
copy into a 1 MB buffer: the 0xE0-byte argument block, the reslock key
list, the engio lists at args +8..+32, the tables at +36..+48, the EDMAC
registers of every channel in use at start, the completion time, and every
engine register list written meanwhile, with its caller. After 3 s without
develop activity, or 60 s without any develop, the hooks are removed. The
probe then writes `ML/LOGS/MLP2.BIN` (raw records) and `ML/LOGS/MLP2.LOG`.

Camera test:
1. Copy `mlpprobe.mo` to `ML/modules`, enable it in the Modules tab, restart.
2. Photo mode (M), image quality RAW (then repeat with RAW+L JPEG).
3. Debug > MLP2 develop probe > SET (status: Armed). Take one photo within 60 s.
4. Wait for the beep / status "Saved". Send `ML/LOGS/MLP2.LOG` and `MLP2.BIN`.

### MLP2 results (photo, RAW)

A RAW photo runs two identical FourIn3Out jobs from `Mem1ToYuv` (args at
0x701B8), then five JPEG (TwoInTwoOut) jobs. Argument block (word offsets):
+0 reslock key list (ROM FF92DA38, 23 keys), +8..+32 engio lists (+8 ROM
FF92DA94 158 pairs with the whole geometry, +16 start / +20 stop in ROM, the
rest in RAM), +36 PPR table (512 B, written to C0F08D1C), +40 obinteg (392 B
to C0F0E000), +44 2016 B to C0F21000, +48/+52 "lucky" table and enable (0),
then 24-byte channel blocks: RD1 (+56: ch 0x1A, start flags 4, flags
0x60000000, connection 0, address, offset), RD2 (+80: ch 0x1B, connection
0x21, 512x192 bytes), WR1 (+152: ch 0x14, flags 0x20000001, connection 0x11).

The EDMAC sizes come from list +8 (it writes the channel registers at
C0F26A0C.. for 0x1A, C0F26B0C.. for 0x1B, C0F2640C.. for 0x14): the
5232x3482 raw is read as 18 strips x 8 bands of 360x458 px tiles (288x432
plus overlap), starting 53 rows and 48 px in; WR1 writes 18 x 4 tiles of
576 bytes x 432 rows (17.9 MB, i.e. one byte per output pixel of 5184x3456;
the exact layout is what MLP3 checks).

FF42D2DC is Canon's synchronous helper: lock resources, configure, start,
wait for the Write1 event flag (5 s timeout), stop, unlock.

### MLP3 develop test (in mlpprobe.mo, Debug > MLP3 develop test)

Armed from the ML menu in Live View; it starts once Canon playback has been
open for 1.5 s (the ML menu is not available in playback). Runs FF42D2DC twice on a synthetic 14-bit Bayer frame
(six stripes: grey ramp, each CFA site alone, 64 px bars, flat grey):

- A: the captured job unchanged, 5232x3482 input in an SRM buffer (skipped if
  SRM memory is not available).
- B: the same tiles, fewer of them: 1280x960 input, 4 strips x 2 bands, the
  count/offset registers patched (`patch_test_b`), output 1152 px wide.

RD2 gets a zeroed buffer. Lists in RAM and tables come from
`mlp3_recipe.h`, generated from MLP2.BIN by
`research/mlv_play-rom/mlp2_extract.py`; ROM lists are used in place after
an FNV check. Every log line reopens `ML/LOGS/MLP3.LOG`, so it survives a
hang. Output: `MLP3A.YUV`, `MLP3B.YUV` (output buffers, pre-filled with
0xA5).

### MLP5: hardware resize to the LCD (mlp_resize.h)

The CPU copy of the engine output to the LCD buffer cost 32-36 ms per frame.
Canon's ResizeYuv driver does it on the resizer instead:

| ROM | what |
|---|---|
| FF43334C | synchronous resize: 11 words (src, src line px, w, h, dst, dst line px, w, h, 0, 0, 0); returns 0 or the rate error |
| FF4335B4 / FF600AE4 | rate per axis: pre-reduction 1/2..1/16 plus n/m (m, n <= 1023), result centred in the destination |
| FF4324A4 | SetParameterResizeYuv: locks the resources (waits without timeout) |
| FF432D80 | RequestResizeYuv (EDMAC read/write addresses) |
| FF433114 | finish: EDMAC cleanup, ReleasePathResources |
| FF431D94 | ConvertParameterOfInputAndOutput: splits lines wider than the line buffer |
| FF4332D4 | init, called at boot from sasInit (FF160E24 -> FF360CA4), resources FF925E2C (23) |
| 0x555F0 | driver state (+12 state, +36/+40 semaphores, +108 lock entry) |

Callers in the ROM: sasResize (FF161D68...), Ta10 resize (FF3779C0).
Line widths are in pixels (the EDMAC setup doubles them). mlv_play locks and
releases the same resources with a 100 ms timeout before each call, so a busy
resizer falls back to the CPU copy instead of hanging. The Colour button cycles
engine hw -> engine cpu -> color -> fast -> color14 -> fast14; MLP.LOG has an
"MLP5 resize" line.

## Provenance

MLP code and documentation were generated with Anthropic Claude (see
LLM_POLICY.md: not eligible for upstream as is).

## MLP7: double buffering (no tearing)

The resizer wrote each frame into the buffer the LCD was scanning, which tore the
picture. `mlp_dbuf.h` keeps two 720x480 UYVY buffers; each frame is resized into the
one that is off screen and the display is pointed at it with Canon's
SetImageVramParameter wrapper `FF12FC54(addr, -, -, w, h, cbr, arg)` (as ImagePlayer's
RefreshImageVram does). Event 26 handler `FF128888` stores the address at
`0x3E650+0x118` and calls the callback when the buffer is in use; a rejected
parameter calls it at once without storing the address. The next frame waits for
that callback (200 ms timeout, then single buffer again). `FF12FD4C` waits forever
and is not used. Other renderers switch back to Canon's buffer first (`mlpd_stop`).
Config `play.dbuf` (default on); log line "MLP7 double buffer".

## MLP8: player UI (touch bar, grid, full screen)

`mlp_ui.h`. Touch: Canon's TouchState (state 0x4D3B0) calls the handler at
0x4D3F8 (= +0x48, setter FF334AC8) as `handler(x, y, flag, id)` on every update
(FF3352E8, FF335654); default handler FF334A98 logs "[def. handler] x=%d y=%d".
We chain ours there while the player runs and use the GUI TOUCH/UNTOUCH events.
Bar: timeline (tap seeks: reader jumps to the next VIDF xref, frames carry a seek
generation and older ones are dropped), Prev, Pause, Next, Color, All/Exact, Del
(confirmation dialog), Grid, Exit. Info text only while paused. Grid: 3x3 tiles,
first VIDF of each clip developed on the engine and scaled by the resizer into a
224x128 thumbnail (max 27 cached), length/size from the MLVI header of every chunk;
the render task parks while the grid owns the engine and screen. `play.fullscreen`
(default on) fits the picture to 720x480. Log line "MLP8 ui".

## MLP10: double buffer that actually flips

MLP7 only called SetImageVramParameter (FF12FC54, event 26), which stores the
new address. The display switches when EnableImagePhysicalScreenParameter posts
event 27 (sync FF12FD4C, async FF12FD80(cbr, arg) which returns 13 while the
display state machine is busy). Its handler FF12B0D0 programs the C0F14000
block and stores the callback at 0x3E650+0x80, which the vsync handler calls.
ImagePlayer (FF400494) does exactly this pair. MLP10 posts both and waits for
the vsync callback before drawing into the other buffer. Config `play.dbuf3`
(default on); log line "MLP10 double buffer".

## MLP11: sound

ML's direct ASIF calls hang the EOS M (CONFIG_BEEP is off there). Canon's
players use the SoundDev driver instead; the sound effect player (FF1111xx) and
the movie player (mvpSoundOutPre FF1FCE68) give the sequence used in
mlp_audio.h: SoundDevLock FF10D108, SetSpeaker FF10D6F0, SamplingParamOut
FF10D4A8(rate, bits, channels), SetVolumeOut FF10D51C, ActiveOut FF10D174,
AddBufferOut FF10D434(buf, len), StartOut FF10D204(cbr, arg) with
cbr(arg, ?, done_bytes), StopOut FF10D264, StandbyOut FF10D3E0, UnLock
FF10D12C. A task keeps 3 buffers of 1/8 s queued from the AUDF blocks; video
uses the real-time clock while sound plays; sound restarts at the frame on
screen after pause/seek. Config `play.sound`, `play.volume` (0-10, default 5).
Log line "MLP11 sound".

## In FilmGate

This copy comes from branch `mlv_play2` of anibarro/magiclantern_simplified (commit de5c645), adapted
to FilmGate's older core.  Kept from FilmGate's former player, because the camera needs them:

- The PLAY key is passed on to Canon, which enters playback by itself; Canon's internal events (no key
  code) always pass.  Otherwise powering off hung on the sensor cleaning screen.
- Playback also stops when the sensor cleaning starts, and then does not ask Canon for Live View.
- The decoder task is only started when the camera has task slots to spare (`task_slots_spare()`);
  without it the reader decodes, as before MLP6.
- Canon's "No image" screen is cleared when it draws over the player or the clip library.
- With little memory the player goes on with two frame buffers instead of three.

Paths above that begin with `modules/raw_video/mlv_play` are `modules/mlv_play` here.

### Fewer rows while playing (mlp_skip.h)

Decoder and develop job share registers and take turns.  Scaled from 1728x864 (decode 20 ms, develop
13 ms), a 1736x2214 LJ92 frame would need about 51 + 34 ms (estimate, not measured).  The decoder needs the
whole frame.  The develop job reads it by DMA, so while a clip plays its row step is 3 (odd: the Bayer
order stays): 738 rows instead of 2214.  Paused: every row.  Used from 1.8 MP, only when at least as many
rows are left as the picture has lines on screen, not when zoomed in, and only for frames the engine
reads in place.  If the job times out with the step, it is not used again until the player closes.

### Lowered white level (mlp_level.h)

Replaces the level table of MLP4f/5c/5d.  These clips are decoded to 14 bits and developed in place like all
others; the engine makes the gain (about 15x for 10-bit, 4x for 12-bit clips).  On the first frame of a clip
with new levels, up to five ways to split it between the shading table (C0F08D1C) and the channel gains
(C0F0E000) are compared with an exact picture (cell averages of brightness and colour).  The first that
matches is used, else the closest: playback never falls back to the CPU for this.  A frame too dark to tell
gives a guess; the check is repeated on a later paused frame or the next clip.  The register widths are not
known, so whether 15x can be reached exactly has to be seen on the camera.

### Timings (mlp_stat.h)

Shown under the clip details when paused: averages in ms over the last stretch of playback.
`fps` shown; `read` card; `dec` decoder and its wait for the hardware; `wait` reader without a free buffer;
bits per pixel; `task` if the decoder has its own task; frame buffers.  `row/3` every third row; `eng` develop
and its wait for the hardware; `scale` resizer; `flip` waiting for the display; `all` the whole frame in the
render task.  `err`: hardware busy, lock not free, job timeout, no memory, resizer refused, frames drawn by
the CPU.

Third line: card accesses other than frame data (time, how many per frame shown), waiting for a compressed
buffer, card reads for the sound, and frames skipped to keep up with it.

### Reading (mlp_index.h)

First timings on the camera, 1736x2214 14-bit lossless with sound: 4.8 fps, while read 44, decode 50 and
render 57 ms explain less than that if they overlap.  Not counted were the small reads: one for every
frame header and one for every sound block, which the reader does not use.  Now sound blocks are passed
over by the index, and a compressed frame is read with its header in one access from a sector boundary; the
index gives the length.  The two compressed buffers have the size of the clip's largest frame, and large
frames for the engine 14 bits per pixel, which should leave room for the third frame buffer.  If the engine
then has no room for the full picture on pause, the next frame's buffer is given up until playback goes on;
if it has none while playing, the third buffer goes.

### Frame buffers

With the reads above: 8.9 and 11.1 fps in two runs; still two frame buffers, the
third does not fit, and the reader waited 44 ms per frame for one.  A frame buffer was held from the card read
until the picture was on the display.  Now the decoder takes it when it starts (`mlp_dec_get_buffer`), and the
render task gives it back as soon as the engine has read it, before the scaling.  Two compressed and two frame
buffers then keep the card and the decoder/engine busy at the same time; the limit is decode + develop
(53 + 15 ms, one piece of hardware).  `wait` is now the decoder without a free buffer, `slot` the reader
without a free compressed one: a high `slot` is normal, the decoder is the slower side.

### Dual ISO clips were green

The gain check of clips with a lowered white level took cells 12 rows apart, all of the same exposure of a
Dual ISO clip: too dark, or blown out.  Without a result it guessed white balance x4, and those gains can
clip for red and blue first.  Now the cells come from both exposures, wrong colours count more than wrong
brightness, and the guess is the shading table alone.  The third line of the timings shows `white`, `gain`
split / 1 checked, 2 guessed, and `diff` without a gain and with splits 1..5.

Large clips no longer ask for a third frame buffer: 14.3 fps with two, 14.4 with three.

### 10-bit clips: 16x within 12 bits

On the camera none of the first splits was better than no gain for 10-bit clips (white 2900, 16.6x): the
entries went over 4095, and seem to wrap.  Now they are limited.  Measured differences: 1509 without gain, 454
shading up to its limit, 4300 with white balance 2x, 21 with one stop from C0F0E0F8 and the rest from the
shading.  That one is tried first, the others only if it does not match.
Clipped areas are pink when the gain is too small, as they do not reach the level where all colours clip.
The info panel shows the depth the clip was recorded with (from its white level), not the 14 bits of the container.

### Dual ISO clips: no lines

The exposure changes every two rows, and scaling to the screen in one step left lines.  `mlp_dual.h`: the
picture is first made smaller by 4 (or 2) rows on the resizer, then scaled.  Two passes of the resizer, no
work per frame on the CPU.  Dual ISO is taken from the DISO block, read in file order (in clips recorded
before December 2026 its time is after the last frame), or seen in the first frame: rows two apart, as the
pairs can start on an odd row.
Zoomed in, the rows are shown as they are.
Third diagnostic line: `dual P T (samples) /N lines A B`: P seen in the picture (1, 0, -2 cannot tell), T in the
clip, N rows combined, A B what is left with two rows (from row 0, from row 1).
Thumbnails average 4 rows per line for the same reason (2 gave blue pictures); the cache is "THM3".
