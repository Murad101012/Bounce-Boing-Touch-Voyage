/*
 * The Linux host: a window, the keyboard, and the framebuffer the game
 * draws into.
 *
 * The game talks to this layer through the N-Gage platform API in
 * ../nga/nga.h; nothing in the ported engine knows about SDL.
 */
#ifndef HOST_H
#define HOST_H

#include <stdint.h>

namespace host {

/* The N-Gage 2.0 key set.  The device has a direction pad, a soft key,
 * a menu key and two action buttons (the round and square keys). */
enum Key {
    KEY_NONE = 0,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_SELECT,  /* the soft key / "ok" */
    KEY_MENU,    /* the menu key */
    KEY_ACTION1, /* round button */
    KEY_ACTION2, /* square button */
    KEY_COUNT
};

/* Open the window and start the audio device. */
bool init(const char *title);

/* Pump the event queue, update the key state and redraw the framebuffer. */
void poll();

/* Present the framebuffer, scaled up to fill the window. */
void present();

/* True while the key is held down. */
bool key_down(Key key);

/* True on the frame the key went down. */
bool key_pressed(Key key);

/* True on the frame the key was released. */
bool key_released(Key key);

/* The RGB565 framebuffer, 176x208. */
uint16_t *framebuffer();

/* False once the window has been closed or the process was asked to
 * terminate. */
bool running();

/* Close everything down. */
void shutdown();

} // namespace host

#endif /* HOST_H */
