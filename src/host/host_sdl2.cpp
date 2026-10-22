/*
 * SDL2 host implementation.
 */
#include "host.h"

#include "../nga/nga.h"

#include <SDL.h>

#include <csignal>
#include <cstdio>
#include <cstring>

namespace host {

namespace {

const int SCREEN_W = nga::SCREEN_WIDTH;
const int SCREEN_H = nga::SCREEN_HEIGHT;
const int DEFAULT_SCALE = 3;

SDL_Window *g_window = nullptr;
SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_texture = nullptr;
bool g_down[KEY_COUNT];
bool g_pressed[KEY_COUNT];
bool g_released[KEY_COUNT];
bool g_running = true;

/* The N-Gage 2.0 ran in portrait, so the host window is portrait too. */
int g_scale = DEFAULT_SCALE;

void on_signal(int) {
    g_running = false;
}

Key key_from_scancode(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_UP:
    case SDL_SCANCODE_W:
        return KEY_UP;
    case SDL_SCANCODE_DOWN:
    case SDL_SCANCODE_S:
        return KEY_DOWN;
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_A:
        return KEY_LEFT;
    case SDL_SCANCODE_RIGHT:
    case SDL_SCANCODE_D:
        return KEY_RIGHT;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_SPACE:
        return KEY_SELECT;
    case SDL_SCANCODE_ESCAPE:
    case SDL_SCANCODE_TAB:
        return KEY_MENU;
    case SDL_SCANCODE_Z:
    case SDL_SCANCODE_PERIOD:
        return KEY_ACTION1;
    case SDL_SCANCODE_X:
    case SDL_SCANCODE_COMMA:
        return KEY_ACTION2;
    default:
        return KEY_NONE;
    }
}

} // namespace

bool init(const char *title) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    g_window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED, SCREEN_W * g_scale, SCREEN_H * g_scale,
        SDL_WINDOW_RESIZABLE);
    if (!g_window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return false;
    }

    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) {
        g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!g_renderer) {
        std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return false;
    }

    g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_RGB565,
        SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
    if (!g_texture) {
        std::fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        return false;
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::memset(nga::framebuffer(), 0, (size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t));
    return true;
}

void poll() {
    std::memset(g_pressed, 0, sizeof(g_pressed));
    std::memset(g_released, 0, sizeof(g_released));

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_QUIT:
            g_running = false;
            break;

        case SDL_KEYDOWN:
        case SDL_KEYUP: {
            const Key key = key_from_scancode(ev.key.keysym.scancode);
            if (key == KEY_NONE) {
                break;
            }
            if (ev.type == SDL_KEYDOWN) {
                if (!g_down[key]) {
                    g_pressed[key] = true;
                }
                g_down[key] = true;
            } else {
                if (g_down[key]) {
                    g_released[key] = true;
                }
                g_down[key] = false;
            }
            break;
        }

        default:
            break;
        }
    }
}

void present() {
    SDL_UpdateTexture(g_texture, nullptr, nga::framebuffer(),
        SCREEN_W * (int)sizeof(uint16_t));

    int out_w = 0, out_h = 0;
    SDL_GetRendererOutputSize(g_renderer, &out_w, &out_h);

    /* Keep the 176x208 aspect ratio and use an integer scale, so the
     * picture is exactly the device's pixel grid. */
    int scale = out_w / SCREEN_W;
    if (scale * SCREEN_H > out_h) {
        scale = out_h / SCREEN_H;
    }
    if (scale < 1) {
        scale = 1;
    }
    const int w = SCREEN_W * scale;
    const int h = SCREEN_H * scale;
    const int x = (out_w - w) / 2;
    const int y = (out_h - h) / 2;

    SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, 255);
    SDL_RenderClear(g_renderer);
    SDL_Rect dst = {x, y, w, h};
    SDL_RenderCopy(g_renderer, g_texture, nullptr, &dst);
    SDL_RenderPresent(g_renderer);
}

bool key_down(Key key) { return key > KEY_NONE && key < KEY_COUNT && g_down[key]; }
bool key_pressed(Key key) { return key > KEY_NONE && key < KEY_COUNT && g_pressed[key]; }
bool key_released(Key key) { return key > KEY_NONE && key < KEY_COUNT && g_released[key]; }

uint16_t *framebuffer() { return nga::framebuffer(); }

bool running() { return g_running; }

void shutdown() {
    if (g_texture) {
        SDL_DestroyTexture(g_texture);
        g_texture = nullptr;
    }
    if (g_renderer) {
        SDL_DestroyRenderer(g_renderer);
        g_renderer = nullptr;
    }
    if (g_window) {
        SDL_DestroyWindow(g_window);
        g_window = nullptr;
    }
    SDL_Quit();
}

} // namespace host
