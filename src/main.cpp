/*
 * Bounce Boing Voyage - Linux port.
 *
 * The structure mirrors the original: the simulation runs at a fixed tick
 * rate and the renderer runs at the display rate, so the game does not
 * speed up on a fast monitor.
 */
#include "host/host.h"
#include "nga/nga.h"

#include <cstdio>

namespace {

/* The tick rate of the original N-Gage 2.0 build.  The game keeps its own
 * frame counter; the exact value is read out of the decompiled update
 * loop and filled in here. */
const double TICK_HZ = 30.0;

/* ---------------------------------------------------------- the scene -- */

/* A stand-in for the game's own boot scene while the engine is being
 * ported: it draws the device framebuffer so the display path can be
 * checked end to end. */
void draw_test_pattern() {
    uint16_t *fb = nga::framebuffer();
    for (int y = 0; y < nga::SCREEN_HEIGHT; ++y) {
        for (int x = 0; x < nga::SCREEN_WIDTH; ++x) {
            const int r = (x * nga::RED_MAX) / (nga::SCREEN_WIDTH - 1);
            const int g = (y * nga::GREEN_MAX) / (nga::SCREEN_HEIGHT - 1);
            const int b = ((x + y) * nga::BLUE_MAX) / (nga::SCREEN_WIDTH + nga::SCREEN_HEIGHT - 2);
            fb[y * nga::SCREEN_WIDTH + x] = nga::rgb565(r, g, b);
        }
    }
}

/* ------------------------------------------------------------ the loop -- */

double accumulator = 0.0;
uint32_t last_tick = 0;

void simulate() {
    /* The ported engine's update step goes here. */
}

void render() {
    draw_test_pattern();
}

} // namespace

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (!host::init("Bounce Boing Voyage")) {
        return 1;
    }
    nga::init();

    last_tick = nga::tick();

    while (host::running()) {
        host::poll();

        if (host::key_pressed(host::KEY_MENU)) {
            break;
        }

        const uint32_t now = nga::tick();
        accumulator += (double)(now - last_tick) / 1000.0;
        last_tick = now;

        const double tick_len = 1.0 / TICK_HZ;
        int steps = 0;
        while (accumulator >= tick_len && steps < 8) {
            simulate();
            accumulator -= tick_len;
            ++steps;
        }
        if (steps == 8) {
            /* Fell too far behind; drop the backlog rather than
             * spiralling. */
            accumulator = 0.0;
        }

        render();
        host::present();
    }

    nga::shutdown();
    host::shutdown();
    return 0;
}
