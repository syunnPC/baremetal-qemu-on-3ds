/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/util.h"
#include "ui/console.h"
#include "ui/input.h"

#include "../../platform/arm11/Display.h"
#include "DisplayScale.h"
#include "BootProfile.h"
#include "Host.h"
#include "Input.h"

typedef struct CtrLcdHead {
    DisplayChangeListener listener;
    DisplaySurface *surface;
    int left, top, right, bottom;
    bool dirty;
    bool resized;
} CtrLcdHead;

static CtrLcdHead heads[2];
static bool stacked;
static bool return_down;
static bool keyboard;
static QEMUTimer *input_timer;
static uint32_t scaled_pixels[CTR_DISPLAY_TOP_WIDTH * CTR_DISPLAY_HEIGHT];

static void ctr_lcd_update(DisplayChangeListener *listener,
                           int x, int y, int width, int height)
{
    CtrLcdHead *head = container_of(listener, CtrLcdHead, listener);

    if (head->dirty) {
        head->left = MIN(head->left, x);
        head->top = MIN(head->top, y);
        head->right = MAX(head->right, x + width);
        head->bottom = MAX(head->bottom, y + height);
    } else {
        head->left = x;
        head->top = y;
        head->right = x + width;
        head->bottom = y + height;
        head->dirty = true;
    }
}

static void ctr_lcd_switch(DisplayChangeListener *listener,
                           DisplaySurface *surface)
{
    CtrLcdHead *head = container_of(listener, CtrLcdHead, listener);

    head->surface = surface;
    head->resized = true;
    head->dirty = false;
    if (surface) {
        ctr_lcd_update(listener, 0, 0,
                       surface_width(surface), surface_height(surface));
    }
}

static bool ctr_lcd_format(DisplayChangeListener *listener,
                           pixman_format_code_t format)
{
    return pixman_format_supported_source(format);
}

static void ctr_lcd_present(CtrLcdHead *head, enum CtrDisplay screen,
                            int source_x, int source_y,
                            int source_width, int source_height, int panel_width)
{
    DisplaySurface *surface = head->surface;
    int stride = surface_stride(surface);
    const uint8_t *pixels = surface_data(surface);
    pixman_format_code_t format = surface_format(surface);
    int width = panel_width;
    int height = CTR_DISPLAY_HEIGHT;
    int left = MAX(0, head->left - source_x);
    int top = MAX(0, head->top - source_y);
    int right = MIN(source_width, head->right - source_x);
    int bottom = MIN(source_height, head->bottom - source_y);

    if (left >= right || top >= bottom) {
        return;
    }

    if (source_width == width && source_height == height &&
        stride > 0 &&
        (format == PIXMAN_LE_x8r8g8b8 || format == PIXMAN_LE_a8r8g8b8)) {
        pixels += (size_t)(source_y + top) * stride + (source_x + left) * 4;
        ctr_display_present_at(screen, left, top, pixels,
                               right - left, bottom - top, stride);
        return;
    }

    if ((int64_t)source_width * height > (int64_t)source_height * width) {
        height = MAX(1, (int64_t)source_height * width / source_width);
    } else {
        width = MAX(1, (int64_t)source_width * height / source_height);
    }

    struct CtrScaleRect clip;
    pixman_transform_t transform;
    if (!ctr_scale_clip(&clip, &transform, source_x, source_y,
                        source_width, source_height, width, height,
                        head->left, head->top, head->right, head->bottom)) {
        return;
    }

    g_autoptr(pixman_image_t) src = pixman_image_create_bits(
        format, surface_width(surface), surface_height(surface),
        (uint32_t *)surface_data(surface), stride);
    g_autoptr(pixman_image_t) dst = pixman_image_create_bits(
        PIXMAN_LE_x8r8g8b8, clip.Width, clip.Height, scaled_pixels, clip.Width * 4);

    if (!src || !dst || !pixman_image_set_transform(src, &transform)) {
        return;
    }

    pixman_image_composite32(PIXMAN_OP_SRC, src, NULL, dst,
                             clip.X, clip.Y, 0, 0, 0, 0, clip.Width, clip.Height);
    ctr_display_present_at(screen, (panel_width - width) / 2 + clip.X,
                           (CTR_DISPLAY_HEIGHT - height) / 2 + clip.Y,
                           (const uint8_t *)scaled_pixels,
                           clip.Width, clip.Height, clip.Width * 4);
}

static void ctr_lcd_poll_keys(QemuConsole *console)
{
    const uint16_t return_buttons = (1U << 0) | (1U << 3); /* A and START */
    uint16_t pad = *(const volatile uint16_t *)CTR_HOST_HID_PAD;
    bool down = (pad & return_buttons) != return_buttons;

    if (down != return_down) {
        return_down = down;
        qemu_input_event_send_key_qcode(console, Q_KEY_CODE_RET, down);
    }
}

static void ctr_lcd_keyboard_pixel(int x, int y, uint32_t rgb, void *opaque)
{
    uint32_t *pixels = opaque;

    pixels[y * CTR_DISPLAY_BOTTOM_WIDTH + x] = rgb;
}

static void ctr_lcd_draw_keyboard(void)
{
    ctr_host_keyboard_draw(ctr_lcd_keyboard_pixel, scaled_pixels);
    ctr_display_present(CTR_DISPLAY_BOTTOM, (const uint8_t *)scaled_pixels,
                        CTR_DISPLAY_BOTTOM_WIDTH, CTR_DISPLAY_HEIGHT,
                        CTR_DISPLAY_BOTTOM_WIDTH * sizeof (*scaled_pixels));
}

static void ctr_lcd_key_event(const char *name, bool down, void *opaque)
{
    QemuConsole *console = opaque;
    int code = qapi_enum_parse(&QKeyCode_lookup, name, -1, NULL);

    if (code >= 0) {
        qemu_input_event_send_key_qcode(console, code, down);
    }
}

static void ctr_lcd_pointer_move(int dx, int dy, void *opaque)
{
    static int x = CTR_DISPLAY_TOP_WIDTH / 2;
    static int y = CTR_DISPLAY_HEIGHT / 2;
    QemuConsole *console = opaque;

    x = CLAMP(x + dx, 0, CTR_DISPLAY_TOP_WIDTH - 1);
    y = CLAMP(y + dy, 0, CTR_DISPLAY_HEIGHT - 1);
    if (qemu_input_is_absolute(console)) {
        qemu_input_queue_abs(console, INPUT_AXIS_X, x,
                             0, CTR_DISPLAY_TOP_WIDTH - 1);
        qemu_input_queue_abs(console, INPUT_AXIS_Y, y,
                             0, CTR_DISPLAY_HEIGHT - 1);
    } else {
        qemu_input_queue_rel(console, INPUT_AXIS_X, dx);
        qemu_input_queue_rel(console, INPUT_AXIS_Y, dy);
    }
}

static void ctr_lcd_pointer_button(enum CtrPointerButton button, bool down,
                                   void *opaque)
{
    static const InputButton map[] = {
        [CTR_POINTER_LEFT] = INPUT_BUTTON_LEFT,
        [CTR_POINTER_RIGHT] = INPUT_BUTTON_RIGHT,
        [CTR_POINTER_WHEEL_UP] = INPUT_BUTTON_WHEEL_UP,
        [CTR_POINTER_WHEEL_DOWN] = INPUT_BUTTON_WHEEL_DOWN,
    };

    qemu_input_queue_btn(opaque, map[button], down);
}

static void ctr_lcd_pointer_sync(void *opaque)
{
    (void)opaque;
    qemu_input_event_sync();
}

static void ctr_lcd_input_poll(void *opaque)
{
    static uint16_t prior;
    static bool profile_visible;
    static int64_t profile_next_draw;
    static const struct CtrPointerEvents events = {
        .move = ctr_lcd_pointer_move,
        .button = ctr_lcd_pointer_button,
        .sync = ctr_lcd_pointer_sync,
    };
    QemuConsole *console = opaque;
    struct CtrHostInput sample;

    ctr_host_input_sample(&sample);
    int64_t now = qemu_clock_get_ms(QEMU_CLOCK_REALTIME);
    timer_mod(input_timer, now + 16);

    if (ctr_boot_profile_active() && (sample.buttons & (1U << 2))) {
        if (!profile_visible) {
            struct CtrHostInput released = { 0 };

            ctr_host_keyboard_update(false, 0, 0, ctr_lcd_key_event, console);
            ctr_host_pointer_update(&released, &prior, &events, console);
            profile_visible = true;
            profile_next_draw = now;
        }
        if (now >= profile_next_draw) {
            ctr_boot_profile_show();
            profile_next_draw = now + 500;
        }
        return;
    }
    if (profile_visible) {
        profile_visible = false;
        ctr_lcd_draw_keyboard();
    }
    if (ctr_host_keyboard_update(sample.touch, sample.touch_x, sample.touch_y,
                                 ctr_lcd_key_event, console)) {
        ctr_lcd_draw_keyboard();
    }
    ctr_host_pointer_update(&sample, &prior, &events, console);
}

static void ctr_lcd_render(CtrLcdHead *head, enum CtrDisplay screen)
{
    DisplayChangeListener *listener = &head->listener;

    graphic_hw_update(listener->con);

    if (head->resized) {
        ctr_display_fill(screen, 0, 0, 0);
        if (!keyboard && screen == CTR_DISPLAY_TOP && !heads[1].listener.con) {
            ctr_display_fill(CTR_DISPLAY_BOTTOM, 0, 0, 0);
        }
        head->resized = false;
    }
    if (!head->dirty) {
        return;
    }
    if (surface_is_placeholder(head->surface)) {
        head->dirty = false;
        return;
    }

    int width = surface_width(head->surface);
    int height = surface_height(head->surface);

    if (!keyboard && screen == CTR_DISPLAY_TOP && !heads[1].listener.con &&
        (stacked || (width == CTR_DISPLAY_TOP_WIDTH &&
                     height == 2 * CTR_DISPLAY_HEIGHT)) && height >= 2) {
        int upper_height = height / 2;
        int lower_width = MAX(1, width * CTR_DISPLAY_BOTTOM_WIDTH /
                                 CTR_DISPLAY_TOP_WIDTH);

        ctr_lcd_present(head, CTR_DISPLAY_TOP, 0, 0,
                        width, upper_height, CTR_DISPLAY_TOP_WIDTH);
        ctr_lcd_present(head, CTR_DISPLAY_BOTTOM,
                        (width - lower_width) / 2, upper_height, lower_width,
                        height - upper_height, CTR_DISPLAY_BOTTOM_WIDTH);
    } else {
        ctr_lcd_present(head, screen, 0, 0, width, height,
                        screen == CTR_DISPLAY_TOP
                            ? CTR_DISPLAY_TOP_WIDTH : CTR_DISPLAY_BOTTOM_WIDTH);
    }
    head->dirty = false;
}

static void ctr_lcd_refresh(DisplayChangeListener *listener)
{
    CtrLcdHead *head = container_of(listener, CtrLcdHead, listener);
    enum CtrDisplay screen = head == &heads[0]
        ? CTR_DISPLAY_TOP : CTR_DISPLAY_BOTTOM;
    bool profile = ctr_boot_profile_active();

    if (!keyboard && screen == CTR_DISPLAY_TOP) {
        ctr_lcd_poll_keys(listener->con);
    }
    uint32_t start = profile ? ctr_host_watchdog_counter() : 0;
    ctr_lcd_render(head, screen);
    if (profile) {
        ctr_boot_profile_record(CtrBootLcd, start - ctr_host_watchdog_counter());
    }
}

static const DisplayChangeListenerOps ctr_lcd_ops = {
    .dpy_name = "ctrboot",
    .dpy_refresh = ctr_lcd_refresh,
    .dpy_gfx_switch = ctr_lcd_switch,
    .dpy_gfx_update = ctr_lcd_update,
    .dpy_gfx_check_format = ctr_lcd_format,
};

static void ctr_lcd_init(DisplayState *ds, DisplayOptions *opts)
{
    stacked = opts->u.ctrboot.stacked;
    keyboard = opts->u.ctrboot.keyboard;
    unsigned output = 0;

    if (stacked && keyboard) {
        error_report("The ctrboot display cannot combine keyboard=on with stacked=on");
        exit(EXIT_FAILURE);
    }

    if (opts->u.ctrboot.profile && !keyboard) {
        error_report("The ctrboot display profile requires keyboard=on");
        exit(EXIT_FAILURE);
    }
    if (opts->u.ctrboot.profile) {
        ctr_boot_profile_enable();
    }

    for (unsigned index = 0; output < ((stacked || keyboard) ? 1 : G_N_ELEMENTS(heads)); index++) {
        QemuConsole *console = qemu_console_lookup_by_index(index);

        if (!console) {
            break;
        }
        if (qemu_console_is_graphic(console)) {
            heads[output++].listener.con = console;
        }
    }

    if (!output && !keyboard) {
        return;
    }
    ctr_host_claim_display();
    if (keyboard) {
        ctr_display_fill(CTR_DISPLAY_TOP, 0, 0, 0);
        ctr_lcd_draw_keyboard();
        input_timer = timer_new_ms(QEMU_CLOCK_REALTIME, ctr_lcd_input_poll,
                                   heads[0].listener.con);
        timer_mod(input_timer, qemu_clock_get_ms(QEMU_CLOCK_REALTIME));
    }
    for (unsigned i = 0; i < output; i++) {
        DisplayChangeListener *listener = &heads[i].listener;
        QemuUIInfo mode = {
            .width = i == 0 ? CTR_DISPLAY_TOP_WIDTH : CTR_DISPLAY_BOTTOM_WIDTH,
            .height = stacked ? 2 * CTR_DISPLAY_HEIGHT : CTR_DISPLAY_HEIGHT,
            .xoff = i * (CTR_DISPLAY_TOP_WIDTH - CTR_DISPLAY_BOTTOM_WIDTH) / 2,
            .yoff = i * CTR_DISPLAY_HEIGHT,
            .refresh_rate = 60000,
        };

        dpy_set_ui_info(listener->con, &mode, false);
        listener->ops = &ctr_lcd_ops;
        register_displaychangelistener(listener);
        update_displaychangelistener(listener, 33);
    }
}

static QemuDisplay qemu_display_ctrboot = {
    .type = DISPLAY_TYPE_CTRBOOT,
    .init = ctr_lcd_init,
};

static void register_ctrboot(void)
{
    qemu_display_register(&qemu_display_ctrboot);
}

type_init(register_ctrboot);
