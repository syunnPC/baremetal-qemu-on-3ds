/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static uint16_t read16(uintptr_t address);
static void write16(uintptr_t address, uint16_t value);
static uint32_t read32(uintptr_t address);
static void write32(uintptr_t address, uint32_t value);

#define CTR_INPUT_TEST
#include "../system/host/Input.c"

static uint8_t regs[256];
static uint8_t adcs[52];
static uint8_t page_register;
static uint8_t command;
static uint16_t pad = 0xffff, select;
static unsigned transfer_length, offset, poll_reads;
static bool available = true, timeout;
static uint32_t counter, counter_step;

uint32_t ctr_host_watchdog_counter(void)
{
    counter -= counter_step;
    return counter;
}

static uint16_t read16(uintptr_t address)
{
    assert(address == CTR_HOST_HID_PAD || address == SPI_SELECT);
    return address == CTR_HOST_HID_PAD ? pad : select;
}

static void write16(uintptr_t address, uint16_t value)
{
    assert(address == SPI_SELECT && value == 2);
    select = value;
}

static uint32_t read32(uintptr_t address)
{
    switch (address) {
    case SPI_CONTROL:
        poll_reads++;
        return timeout ? SPI_BUSY : 0;
    case SPI_FIFO_STATUS:
        return 0;
    case SPI_FIFO:
        assert(command & 1);
        if (page_register == 0x67) {
            assert(transfer_length == 1 && command == 0x4d);
            return regs[command >> 1] | (available ? 0 : 2);
        }
        assert(page_register == 0xfb && command == 3 && transfer_length == 52);
        uint32_t word = 0;
        for (unsigned i = 0; i < 4; i++) {
            assert(offset < sizeof(adcs));
            word |= (uint32_t)adcs[offset++] << (8 * i);
        }
        return word;
    default:
        assert(false);
        return 0;
    }
}

static void write32(uintptr_t address, uint32_t value)
{
    switch (address) {
    case SPI_LENGTH:
        transfer_length = value;
        offset = 0;
        break;
    case SPI_FIFO:
        command = value;
        if (transfer_length == 2) {
            if (!command) {
                page_register = value >> 8;
            } else {
                assert(page_register == 0x67 && !(command & 1));
                regs[command >> 1] = value >> 8;
            }
        } else {
            assert(transfer_length == 1);
        }
        break;
    case SPI_CONTROL:
        assert(value == 0x8005 || value == 0xa005);
        break;
    case SPI_CHIP_SELECT:
        assert(value == 0);
        break;
    case SPI_INT_MASK:
    case SPI_INT_STATUS:
        assert(value == 7);
        break;
    default:
        assert(false);
    }
}

static void set_adc(unsigned index, unsigned value)
{
    adcs[2 * index] = value >> 8;
    adcs[2 * index + 1] = value;
}

static void test_hardware(void)
{
    struct CtrHostInput sample;

    pad ^= 1u << 3;
    set_adc(0, 4095);
    set_adc(5, 2048);
    set_adc(10, 4095);
    set_adc(18, 0);
    ctr_host_input_sample(&sample);
    assert(sample.buttons == 1u << 3);
    assert(sample.touch && sample.touch_x == 319 && sample.touch_y == 120);
    assert(sample.circle_x == 127 && sample.circle_y == 127);

    set_adc(0, 0x1000);
    set_adc(10, 0);
    set_adc(18, 4095);
    ctr_host_input_sample(&sample);
    assert(!sample.touch && sample.circle_y == -128 && sample.circle_x == -127);

    set_adc(0, 1);
    set_adc(10, 2100);
    set_adc(18, 1996);
    ctr_host_input_sample(&sample);
    assert(sample.touch && sample.circle_x == 0 && sample.circle_y == 0);
    available = false;
    for (int i = 0; i < 4; i++) {
        ctr_host_input_sample(&sample);
        assert(sample.touch);
    }
    ctr_host_input_sample(&sample);
    assert(!sample.touch && sample.buttons == 1u << 3);

    timeout = true;
    counter = 2000;
    counter_step = 1000;
    poll_reads = 0;
    assert(!wait_clear(SPI_CONTROL, SPI_BUSY));
    assert(poll_reads == 135 && counter > UINT32_MAX - 135000);

    counter_step = 0;
    poll_reads = 0;
    ctr_host_input_sample(&sample);
    assert(!sample.touch && poll_reads == 8192);
}

enum PointerEventType { MOVE, BUTTON, SYNC };

struct PointerEvent {
    enum PointerEventType type;
    int first, second;
};

struct PointerState {
    struct PointerEvent log[8];
    unsigned count;
    uint16_t buttons;
};

static void add_pointer_event(struct PointerState *state, enum PointerEventType type,
                              int first, int second)
{
    assert(state->count < sizeof(state->log) / sizeof(state->log[0]));
    state->log[state->count++] = (struct PointerEvent){ type, first, second };
}

static void pointer_move(int dx, int dy, void *opaque)
{
    add_pointer_event(opaque, MOVE, dx, dy);
}

static void pointer_button(enum CtrPointerButton button, bool down, void *opaque)
{
    add_pointer_event(opaque, BUTTON, button, down);
}

static void pointer_sync(void *opaque)
{
    add_pointer_event(opaque, SYNC, 0, 0);
}

static void pointer_sample(struct PointerState *state, uint16_t buttons, int x, int y)
{
    static const struct CtrPointerEvents events = {
        .move = pointer_move,
        .button = pointer_button,
        .sync = pointer_sync,
    };
    struct CtrHostInput sample = { .buttons = buttons, .circle_x = x, .circle_y = y };

    state->count = 0;
    ctr_host_pointer_update(&sample, &state->buttons, &events, state);
}

static void check_pointer_event(const struct PointerState *state, unsigned index,
                                enum PointerEventType type, int first, int second)
{
    assert(index < state->count);
    const struct PointerEvent *event = &state->log[index];

    assert(event->type == type && event->first == first && event->second == second);
}

static void check_alias(uint16_t a, uint16_t b, enum CtrPointerButton button)
{
    struct PointerState state = { 0 };

    pointer_sample(&state, a, 0, 0);
    assert(state.count == 2);
    check_pointer_event(&state, 0, BUTTON, button, true);
    check_pointer_event(&state, 1, SYNC, 0, 0);
    pointer_sample(&state, a | b, 0, 0);
    assert(state.count == 0);
    pointer_sample(&state, b, 0, 0);
    assert(state.count == 0);
    pointer_sample(&state, 0, 0, 0);
    assert(state.count == 2);
    check_pointer_event(&state, 0, BUTTON, button, false);
    check_pointer_event(&state, 1, SYNC, 0, 0);
}

static void test_pointer(void)
{
    enum { A = 1 << 0, B = 1 << 1, RIGHT = 1 << 4, LEFT = 1 << 5,
           UP = 1 << 6, DOWN = 1 << 7, R = 1 << 8, L = 1 << 9 };
    struct PointerState state = { 0 };

    check_alias(A, L, CTR_POINTER_LEFT);
    check_alias(L, A, CTR_POINTER_LEFT);
    check_alias(B, R, CTR_POINTER_RIGHT);
    check_alias(R, B, CTR_POINTER_RIGHT);

    pointer_sample(&state, RIGHT | LEFT, 15, -15);
    assert(state.count == 0);
    pointer_sample(&state, A, 127, 32);
    assert(state.count == 3);
    check_pointer_event(&state, 0, MOVE, 7, -2);
    check_pointer_event(&state, 1, BUTTON, CTR_POINTER_LEFT, true);
    check_pointer_event(&state, 2, SYNC, 0, 0);
    pointer_sample(&state, A, -128, -48);
    assert(state.count == 2);
    check_pointer_event(&state, 0, MOVE, -8, 3);
    check_pointer_event(&state, 1, SYNC, 0, 0);

    pointer_sample(&state, A | UP | DOWN, 0, 0);
    assert(state.count == 8);
    for (unsigned i = 0; i < 2; i++) {
        int button = CTR_POINTER_WHEEL_UP + i;

        check_pointer_event(&state, i * 4, BUTTON, button, true);
        check_pointer_event(&state, i * 4 + 1, SYNC, 0, 0);
        check_pointer_event(&state, i * 4 + 2, BUTTON, button, false);
        check_pointer_event(&state, i * 4 + 3, SYNC, 0, 0);
    }
    pointer_sample(&state, A | UP | DOWN, 0, 0);
    assert(state.count == 0);
    pointer_sample(&state, A | UP, 0, 0);
    assert(state.count == 0);
    pointer_sample(&state, A | UP | DOWN, 0, 0);
    assert(state.count == 4);
    check_pointer_event(&state, 0, BUTTON, CTR_POINTER_WHEEL_DOWN, true);
    check_pointer_event(&state, 1, SYNC, 0, 0);
    check_pointer_event(&state, 2, BUTTON, CTR_POINTER_WHEEL_DOWN, false);
    check_pointer_event(&state, 3, SYNC, 0, 0);
}

static const char *names[32];
static bool directions[32];
static unsigned events;

static void key_event(const char *name, bool down, void *opaque)
{
    (void)opaque;
    assert(events < sizeof(names) / sizeof(names[0]));
    names[events] = name;
    directions[events++] = down;
}

static void tap(int x, int y)
{
    ctr_host_keyboard_update(true, x, y, key_event, NULL);
    ctr_host_keyboard_update(false, x, y, key_event, NULL);
}

static void check_event(unsigned index, const char *name, bool down)
{
    assert(index < events && !strcmp(names[index], name) && directions[index] == down);
}

static uint8_t pixels[240][320][3];

static void paint(int x, int y, uint32_t rgb, void *opaque)
{
    (void)opaque;
    assert(x >= 0 && x < 320 && y >= 0 && y < 240);
    pixels[y][x][0] = rgb >> 16;
    pixels[y][x][1] = rgb >> 8;
    pixels[y][x][2] = rgb;
}

static void save_page(const char *path)
{
    ctr_host_keyboard_draw(paint, NULL);
    if (path) {
        FILE *file = fopen(path, "wb");
        assert(file);
        assert(fprintf(file, "P6\n320 240\n255\n") > 0);
        assert(fwrite(pixels, 1, sizeof(pixels), file) == sizeof(pixels));
        assert(fclose(file) == 0);
    }
}

struct KeyInventory {
    const char *codes[104];
    unsigned count;
};

static void inventory_key(const char *name, bool down, void *opaque)
{
    struct KeyInventory *inventory = opaque;

    if (!down) {
        return;
    }
    for (unsigned i = 0; i < inventory->count; i++) {
        if (!strcmp(inventory->codes[i], name)) {
            return;
        }
    }
    assert(inventory->count < sizeof(inventory->codes) / sizeof(inventory->codes[0]));
    inventory->codes[inventory->count++] = name;
}

static void test_inventory(void)
{
    struct KeyInventory inventory = { 0 };

    for (int page = 0; page < 3; page++) {
        ctr_host_keyboard_update(true, 40 + page * 80, 12, inventory_key, &inventory);
        ctr_host_keyboard_update(false, 0, 0, inventory_key, &inventory);
        for (int row = 0; row < 5; row++) {
            for (int x = 0; x < 320; x += 5) {
                ctr_host_keyboard_update(true, x, 45 + row * 35, inventory_key, &inventory);
                ctr_host_keyboard_update(false, 0, 0, inventory_key, &inventory);
            }
        }
    }
    ctr_host_keyboard_reset(inventory_key, &inventory);
    assert(inventory.count == 104);
}

int main(int argc, char **argv)
{
    assert(argc == 1 || argc == 4);
    test_hardware();
    test_pointer();
    save_page(argc == 4 ? argv[1] : NULL);
    tap(12, 185);
    tap(72, 185);
    tap(120, 12);
    save_page(argc == 4 ? argv[2] : NULL);
    tap(45, 154);
    assert(events == 6);
    check_event(0, "ctrl", true);
    check_event(1, "alt", true);
    check_event(2, "delete", true);
    check_event(3, "delete", false);
    check_event(4, "alt", false);
    check_event(5, "ctrl", false);

    events = 0;
    tap(20, 12);
    tap(45, 185);
    assert(ctr_host_keyboard_update(true, 110, 81, key_event, NULL));
    assert(!ctr_host_keyboard_update(true, 150, 81, key_event, NULL));
    assert(ctr_host_keyboard_update(false, 150, 81, key_event, NULL));
    assert(events == 4);
    check_event(0, "meta_l", true);
    check_event(1, "r", true);
    check_event(2, "r", false);
    check_event(3, "meta_l", false);

    events = 0;
    tap(307, 185);
    tap(280, 12);
    assert(events == 2);
    check_event(0, "ctrl_r", true);
    check_event(1, "ctrl_r", false);
    tap(200, 12);
    save_page(argc == 4 ? argv[3] : NULL);
    assert(ctr_host_keyboard_update(true, 290, 149, key_event, NULL));
    ctr_host_keyboard_reset(key_event, NULL);
    assert(events == 4);
    check_event(2, "kp_enter", true);
    check_event(3, "kp_enter", false);
    test_inventory();
    return 0;
}
