Computer-side tests (not part of the camera build)

Run:   sh tests/run.sh        (needs gcc and python3)

What is checked:
 - film_tests.c      the Film Format table (shape, sizes, alignment, bottom-bar text)
 - settings_tests.c  the saved-settings table, range checks and version migrations
 - ltc_tests.c       the timecode decoder, fed with generated LTC audio
 - player_tests.c    the player's software renderer (mlp_render.h): raw unpacking (10/12/14/16-bit)
                     and the drawn pixels against a reference;
                     the rows the image engine reads when large clips play (mlp_skip.h);
                     the gain check for clips with a lowered white level (mlp_level.h)
 - sampling_tests.c  every mode: the sampling written into the clips is the one the sensor is set to

The tests copy the real code out of the camera source, so they test what is built.
They cannot test anything that needs the camera (display, recording, buttons).
