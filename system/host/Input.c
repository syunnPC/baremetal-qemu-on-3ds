/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <CtrArm11Clock.h>

#include "Input.h"
#include "Host.h"

#ifndef CTR_INPUT_TEST
#define REG16(address) (*(volatile uint16_t *)(uintptr_t)(address))
#define REG32(address) (*(volatile uint32_t *)(uintptr_t)(address))

static uint32_t read32(uintptr_t address)
{
    return REG32(address);
}

static void write32(uintptr_t address, uint32_t value)
{
    REG32(address) = value;
}

static uint16_t read16(uintptr_t address)
{
    return REG16(address);
}

static void write16(uintptr_t address, uint16_t value)
{
    REG16(address) = value;
}
#endif

#define SPI_SELECT 0x101401c0u
#define SPI_CONTROL 0x10142800u
#define SPI_CHIP_SELECT 0x10142804u
#define SPI_LENGTH 0x10142808u
#define SPI_FIFO 0x1014280cu
#define SPI_FIFO_STATUS 0x10142810u
#define SPI_INT_MASK 0x10142818u
#define SPI_INT_STATUS 0x1014281cu

#define SPI_BUSY 0x8000u
#define SPI_SEND 0x2000u
#define SPI_CLOCK_16MHZ 5u

static int codec_page = -1;
static unsigned retry, stale;
static bool codec_ready;
static struct CtrHostInput analog;

static bool wait_clear(uintptr_t address, uint32_t mask)
{
    /* Even the 52-byte ADC transfer takes only 26 us at 16 MHz. */
    const uint32_t timeout_ticks = CtrWatchdogHz / 1000;
    uint32_t start = ctr_host_watchdog_counter();
    uint32_t previous = start;
    unsigned stalled = 0;
    while (read32(address) & mask) {
        uint32_t now = ctr_host_watchdog_counter();
        stalled = now == previous ? stalled + 1 : 0;
        if (start - now >= timeout_ticks || stalled >= 8192) {
            return false;
        }
        previous = now;
    }
    return true;
}

static bool codec_transfer(uint32_t command, unsigned length,
                           uint32_t *reply, unsigned count)
{
    bool okay = false;

    if (!wait_clear(SPI_CONTROL, SPI_BUSY)) {
        goto done;
    }
    write32(SPI_LENGTH, length);
    write32(SPI_CONTROL, SPI_BUSY | SPI_SEND | SPI_CLOCK_16MHZ);
    if (!wait_clear(SPI_FIFO_STATUS, 1)) {
        goto done;
    }
    write32(SPI_FIFO, command);
    if (!wait_clear(SPI_CONTROL, SPI_BUSY)) {
        goto done;
    }

    if (count) {
        write32(SPI_LENGTH, count);
        write32(SPI_CONTROL, SPI_BUSY | SPI_CLOCK_16MHZ);
        for (unsigned offset = 0; offset < count; offset += 4) {
            if ((offset % 32) == 0 && !wait_clear(SPI_FIFO_STATUS, 1)) {
                goto done;
            }
            *reply++ = read32(SPI_FIFO);
        }
        if (!wait_clear(SPI_CONTROL, SPI_BUSY)) {
            goto done;
        }
    }
    okay = true;

done:
    write32(SPI_CHIP_SELECT, 0);
    if (!okay) {
        codec_page = -1;
    }
    return okay;
}

static bool select_page(unsigned page)
{
    if (codec_page == (int)page) {
        return true;
    }
    if (!codec_transfer(page << 8, 2, NULL, 0)) {
        return false;
    }
    codec_page = page;
    return true;
}

static bool initialize_codec(void)
{
    /* Enable touchscreen and Circle Pad conversions using factory defaults. */
    static const uint8_t settings[][2] = {
        { 0x24, 0x98 }, { 0x26, 0x00 }, { 0x25, 0x43 }, { 0x24, 0x18 },
        { 0x17, 0x43 }, { 0x19, 0x69 }, { 0x1b, 0x80 }, { 0x27, 0x11 },
        { 0x26, 0xec }, { 0x24, 0x18 }, { 0x25, 0x53 },
    };
    uint32_t verify;

    write16(SPI_SELECT, read16(SPI_SELECT) | 2);
    if (!(read16(SPI_SELECT) & 2)) {
        return false;
    }
    write32(SPI_INT_MASK, 7);
    write32(SPI_INT_STATUS, 7);
    if (!select_page(0x67)) {
        return false;
    }
    for (unsigned i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
        if (!codec_transfer((settings[i][0] << 1) | (settings[i][1] << 8),
                            2, NULL, 0)) {
            return false;
        }
    }
    if (!codec_transfer((0x26 << 1) | 1, 1, &verify, 1) || !(verify & 0x80)) {
        return false;
    }
    return true;
}

static unsigned adc_word(const uint32_t *data, unsigned i)
{
    unsigned word = data[i / 2] >> (i % 2 * 16);

    return ((word & 0xff) << 8) | ((word >> 8) & 0xff);
}

static int circle_axis(int value)
{
    /* Leave center noise out of mouse movement. */
    if (value >= -128 && value <= 128) {
        return 0;
    }
    value /= 16;
    return value > 127 ? 127 : value;
}

static bool read_analog(void)
{
    uint32_t status, data[13];

    if (!select_page(0x67) || !codec_transfer(0x4d, 1, &status, 1)) {
        codec_ready = false;
        return false;
    }
    if (status & 2) {
        return false;
    }
    if (!select_page(0xfb) || !codec_transfer(3, 1, data, 52)) {
        codec_ready = false;
        return false;
    }

    unsigned touch_x = adc_word(data, 0);
    unsigned touch_y = adc_word(data, 5);
    analog.touch = (touch_x & 0x1000) == 0;
    analog.touch_x = ((touch_x & 0xfff) * 320) >> 12;
    analog.touch_y = ((touch_y & 0xfff) * 240) >> 12;
    analog.circle_y = circle_axis((int)(adc_word(data, 10) & 0xfff) - 2048);
    analog.circle_x = circle_axis(2048 - (int)(adc_word(data, 18) & 0xfff));
    return true;
}

void ctr_host_input_sample(struct CtrHostInput *sample)
{
    if (!codec_ready) {
        if (retry == 0) {
            codec_ready = initialize_codec();
            retry = 120;
        } else {
            retry--;
        }
    }
    if (codec_ready && read_analog()) {
        stale = 0;
    } else if (++stale >= 5) {
        stale = 5;
        analog = (struct CtrHostInput){ 0 };
    }
    *sample = analog;
    sample->buttons = ~read16(CTR_HOST_HID_PAD) & 0x0fff;
}

void ctr_host_pointer_update(const struct CtrHostInput *sample, uint16_t *prior,
                             const struct CtrPointerEvents *events,
                             void *opaque)
{
    static const uint16_t click[] = { (1u << 0) | (1u << 9), /* A or L */
                                     (1u << 1) | (1u << 8) }; /* B or R */
    static const uint16_t scroll[] = { 1u << 6, 1u << 7 }; /* Up, Down */
    const int dx = sample->circle_x / 16;
    const int dy = -sample->circle_y / 16;
    const uint16_t pressed = sample->buttons & ~*prior;
    bool changed = dx || dy;

    if (changed) {
        events->move(dx, dy, opaque);
    }
    for (unsigned i = 0; i < sizeof(click) / sizeof(click[0]); i++) {
        bool before = (*prior & click[i]) != 0;
        bool down = (sample->buttons & click[i]) != 0;

        if (down != before) {
            events->button(CTR_POINTER_LEFT + i, down, opaque);
            changed = true;
        }
    }
    if (changed) {
        events->sync(opaque);
    }

    for (unsigned i = 0; i < sizeof(scroll) / sizeof(scroll[0]); i++) {
        if (pressed & scroll[i]) {
            events->button(CTR_POINTER_WHEEL_UP + i, true, opaque);
            events->sync(opaque);
            events->button(CTR_POINTER_WHEEL_UP + i, false, opaque);
            events->sync(opaque);
        }
    }
    *prior = sample->buttons;
}
