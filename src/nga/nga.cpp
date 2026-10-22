/*
 * Host implementation of the N-Gage 2.0 platform API.
 *
 * The maths is deliberately written in single precision: the device had no
 * hardware floating point in the game code path, and reassociating the
 * dot products in double precision would change the physics.
 */
#include "nga.h"

#include <chrono>
#include <cstdio>
#include <cstring>

namespace nga {

namespace {

std::chrono::steady_clock::time_point g_start;
bool g_started = false;

uint16_t g_framebuffer[SCREEN_WIDTH * SCREEN_HEIGHT];

} // namespace

float add(float a, float b) { return a + b; }
float sub(float a, float b) { return a - b; }
float mul(float a, float b) { return a * b; }
float div(float a, float b) { return a / b; }

int16_t to_int16(float v) { return (int16_t)v; }

uint16_t *framebuffer() { return g_framebuffer; }

uint16_t rgb565(int r, int g, int b) {
    /* The device used a 0..240 range for every channel and packed the
     * result into RGB565. */
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    if (r > RED_MAX) r = RED_MAX;
    if (g > GREEN_MAX) g = GREEN_MAX;
    if (b > BLUE_MAX) b = BLUE_MAX;
    const int r5 = (r * 31 + RED_MAX / 2) / RED_MAX;
    const int g6 = (g * 63 + GREEN_MAX / 2) / GREEN_MAX;
    const int b5 = (b * 31 + BLUE_MAX / 2) / BLUE_MAX;
    return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

uint32_t tick() {
    if (!g_started) {
        g_start = std::chrono::steady_clock::now();
        g_started = true;
    }
    const auto now = std::chrono::steady_clock::now();
    return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(
        now - g_start).count();
}

void format_double(double value, double limit, char *out, int out_size) {
    if (out_size <= 0) {
        return;
    }
    if (limit > 0.0 && (value > limit || value < -limit)) {
        std::snprintf(out, (size_t)out_size, "%g", limit);
        return;
    }
    std::snprintf(out, (size_t)out_size, "%g", value);
}

void init() {
    std::memset(g_framebuffer, 0, sizeof(g_framebuffer));
}

void shutdown() {
}

} // namespace nga
