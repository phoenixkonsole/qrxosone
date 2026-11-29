// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
//
// The Intuition side of the AROS platform plugin. Only qarosnative.cpp includes the AROS headers
// (their macros and types clash with Qt's); the Qt side talks to it through this small C interface.
#ifndef QAROSNATIVE_H
#define QAROSNATIVE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qa_window qa_window;   // an Intuition window, opaque

enum qa_event_type {
    QA_EV_NONE = 0,
    QA_EV_MOUSE_MOVE,      // x, y: inner area of win; rx, ry: screen
    QA_EV_BUTTON,          // button 1 left, 2 middle, 3 right; down 1/0
    QA_EV_WHEEL,           // wheel: +1 up, -1 down; horizontal in hwheel
    QA_EV_KEY,             // key: QA_KEY_* or 0; ch: the character (Latin-1 from the keymap, 0 none); down
    QA_EV_ACTIVE,          // the window got (down 1) or lost (down 0) the input focus
    QA_EV_RESIZED,         // x, y, w, h: new inner geometry, screen relative
    QA_EV_CLOSE,           // the close gadget
    QA_EV_REFRESH          // x, y, w, h: a part to draw again (inner coordinates)
};

// keys that are not characters, translated from raw key codes
enum qa_key {
    QA_KEY_ESCAPE = 1, QA_KEY_BACKSPACE, QA_KEY_TAB, QA_KEY_RETURN, QA_KEY_ENTER, QA_KEY_DELETE,
    QA_KEY_INSERT, QA_KEY_HOME, QA_KEY_END, QA_KEY_PAGEUP, QA_KEY_PAGEDOWN, QA_KEY_HELP,
    QA_KEY_UP, QA_KEY_DOWN, QA_KEY_LEFT, QA_KEY_RIGHT,
    QA_KEY_F1, QA_KEY_F2, QA_KEY_F3, QA_KEY_F4, QA_KEY_F5, QA_KEY_F6, QA_KEY_F7, QA_KEY_F8,
    QA_KEY_F9, QA_KEY_F10, QA_KEY_F11, QA_KEY_F12,
    QA_KEY_SHIFT, QA_KEY_CONTROL, QA_KEY_ALT, QA_KEY_META, QA_KEY_CAPSLOCK,
    QA_KEY_PAUSE, QA_KEY_PRINT, QA_KEY_SCROLLLOCK, QA_KEY_NUMLOCK
};

// modifier bits in qual
enum { QA_MOD_SHIFT = 1, QA_MOD_CONTROL = 2, QA_MOD_ALT = 4, QA_MOD_META = 8, QA_MOD_KEYPAD = 16 };

typedef struct qa_event {
    int type;
    qa_window *win;
    void *user;            // what qa_open_window was given
    int x, y, w, h;
    int rx, ry;
    int button, down;
    int wheel, hwheel;
    int key;
    unsigned ch;
    unsigned qual;
    uint32_t time_ms;
} qa_event;

// opens the libraries, the public screen, the shared message port and the timer; 0 on failure
int qa_init(void);
void qa_screen_info(int *width, int *height, int *depth, int *dpi);
// the font Intuition uses for title bars (frame sizes before a window opens)
void qa_frame_guess(int borderless, int *l, int *t, int *r, int *b);

// x, y, w, h: the inner area (screen relative). borderless: menus, tooltips, popups, splash screens
qa_window *qa_open_window(void *user, int x, int y, int w, int h, int borderless, int resizable,
                          int activate, const char *utf8_title);
void qa_close_window(qa_window *win);
void qa_set_title(qa_window *win, const char *utf8_title);
void qa_set_geometry(qa_window *win, int x, int y, int w, int h);
void qa_set_limits(qa_window *win, int minw, int minh, int maxw, int maxh);
void qa_inner_geometry(qa_window *win, int *x, int *y, int *w, int *h);
void qa_borders(qa_window *win, int *l, int *t, int *r, int *b);
void qa_activate(qa_window *win);
void qa_to_front(qa_window *win);
void qa_to_back(qa_window *win);
void qa_set_busy(qa_window *win, int busy);
// copies 32-bit pixels (A R G B bytes, as QImage::Format_RGB32 holds them on big endian) into the
// window's inner area at x, y
void qa_blit(qa_window *win, const void *pixels, int stride, int sx, int sy, int x, int y, int w, int h);

// the next waiting message, translated; 0 when there is none
int qa_next_event(qa_event *ev);
// 1 when messages wait on the port
int qa_pending(void);
// waits up to ms milliseconds (or until a message arrives, or Ctrl-C); ms < 0: one slice
void qa_wait(int ms);
// the window under a screen position (one of ours), its user pointer, or 0
void *qa_window_at(int rx, int ry);
void qa_mouse_position(int *rx, int *ry);
uint32_t qa_time_ms(void);
// the number of cores the board reports (1 without the board)
int qa_cpu_count(void);

#ifdef __cplusplus
}
#endif
#endif
