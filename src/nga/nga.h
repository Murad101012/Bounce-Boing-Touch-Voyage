/*
 * The N-Gage 2.0 platform API, as used by Bounce Boing Voyage.
 *
 * The game links nine functions from three platform DLLs (runtime,
 * ngiutil and ArenaEnv).  Everything else it needs comes from Symbian
 * OS itself.  This header re-creates the nine platform entry points plus
 * the handful of services the ported engine has to reach.
 *
 * See docs/formats/n-gage2-platform.md for how each of these was
 * identified from the decompiled call sites.
 *
 * The maths is IEEE-754 single precision: the game itself contains no
 * floating point instructions, every float operation is delegated to the
 * platform, and the identity matrix is stored as three 0x3F800000 words.
 */
#ifndef NGA_H
#define NGA_H

#include <stdint.h>

namespace nga {

/* -------------------------------------------------------------- maths -- */

/* runtime#12 / ngiutil#13 / ngiutil#14 / ngiutil#17.
 * The device passes the floats in general purpose registers and does the
 * arithmetic in software, so these are plain single precision. */
float add(float a, float b);
float sub(float a, float b);
float mul(float a, float b);
float div(float a, float b);

/* runtime#11: float to a 16 bit integer. */
int16_t to_int16(float v);

/* runtime#10: the platform tick, in milliseconds since boot.  The game
 * uses it for every timed behaviour (animations, action delays, the
 * frame pacing), so it has to be monotonic and millisecond accurate. */
uint32_t tick();

/* runtime#9: the double precision formatting helper.  It takes the value
 * and the largest magnitude that may be printed; the game uses it while
 * formatting floating point numbers for the user interface. */
void format_double(double value, double limit, char *out, int out_size);

/* ------------------------------------------------------------- screen -- */

/* The native framebuffer of the N-Gage 2.0 is 176x208 pixels, RGB565,
 * with the channel range limited to 0..240. */
enum {
    SCREEN_WIDTH = 176,
    SCREEN_HEIGHT = 208,
    RED_MAX = 240,
    GREEN_MAX = 240,
    BLUE_MAX = 240
};

/* The framebuffer the renderer draws into. */
uint16_t *framebuffer();

/* 5 bit red, 6 bit green, 5 bit blue, with the 0..240 range the device
 * used.  The renderer and the bitmap loader both go through here. */
uint16_t rgb565(int r, int g, int b);

/* --------------------------------------------------------------- misc -- */

/* Called once before the first frame. */
void init();

/* Called once after the last frame. */
void shutdown();

} // namespace nga

#endif /* NGA_H */
