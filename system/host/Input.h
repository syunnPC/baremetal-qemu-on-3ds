/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CTR_SYSTEM_INPUT_H
#define CTR_SYSTEM_INPUT_H

#include <stdbool.h>
#include <stdint.h>

struct CtrHostInput {
    uint16_t buttons;
    bool touch;
    int touch_x, touch_y;
    int circle_x, circle_y;
};

/* Buttons are active high; Circle Pad is right/up positive. */
void ctr_host_input_sample(struct CtrHostInput *sample);

enum CtrPointerButton {
    CTR_POINTER_LEFT,
    CTR_POINTER_RIGHT,
    CTR_POINTER_WHEEL_UP,
    CTR_POINTER_WHEEL_DOWN,
};

struct CtrPointerEvents {
    void (*move)(int dx, int dy, void *opaque);
    void (*button)(enum CtrPointerButton button, bool down, void *opaque);
    void (*sync)(void *opaque);
};

void ctr_host_pointer_update(const struct CtrHostInput *sample, uint16_t *prior,
                             const struct CtrPointerEvents *events,
                             void *opaque);

typedef void (*CtrKeyboardEvent)(const char *name, bool down, void *opaque);
typedef void (*CtrKeyboardPixel)(int x, int y, uint32_t rgb, void *opaque);
bool ctr_host_keyboard_update(bool touch, int x, int y,
                              CtrKeyboardEvent event, void *opaque);
void ctr_host_keyboard_reset(CtrKeyboardEvent event, void *opaque);
void ctr_host_keyboard_draw(CtrKeyboardPixel pixel, void *opaque);

#endif
