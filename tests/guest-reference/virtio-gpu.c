/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <stdint.h>

enum {
    GPU_GET_DISPLAY_INFO = 0x0100,
    GPU_RESOURCE_CREATE_2D = 0x0101,
    GPU_SET_SCANOUT = 0x0103,
    GPU_RESOURCE_FLUSH = 0x0104,
    GPU_TRANSFER_TO_HOST_2D = 0x0105,
    GPU_RESOURCE_ATTACH_BACKING = 0x0106,
    GPU_OK_NODATA = 0x1100,
    GPU_OK_DISPLAY_INFO = 0x1101,
    GPU_FORMAT_B8G8R8X8 = 2,
    QUEUE_SIZE = 8,
    HEIGHT = 240,
};

struct Descriptor {
    uint64_t address;
    uint32_t length;
    uint16_t flags;
    uint16_t next;
};

struct Available {
    uint16_t flags;
    volatile uint16_t index;
    uint16_t ring[QUEUE_SIZE];
};

struct Used {
    uint16_t flags;
    volatile uint16_t index;
    uint32_t ring[QUEUE_SIZE][2];
};

static volatile uint32_t *registers;
static struct Descriptor descriptors[QUEUE_SIZE] __attribute__((aligned(16)));
static struct Available available __attribute__((aligned(2)));
static struct Used used __attribute__((aligned(4)));
static uint32_t request[14];
static volatile uint32_t response[128];
static uint32_t backing[2 * 400 * HEIGHT];

static void require(int condition)
{
    if (!condition) {
#if defined(__arm__)
        __asm__ volatile("bkpt #0");
#else
        __asm__ volatile("ebreak");
#endif
        for (;;) {
        }
    }
}

static void write_reg(unsigned offset, uint32_t value)
{
    registers[offset / 4] = value;
}

static uint32_t read_reg(unsigned offset)
{
    return registers[offset / 4];
}

static void barrier(void)
{
#if defined(__arm__)
    __asm__ volatile("dmb sy" ::: "memory");
#else
    __asm__ volatile("fence iorw, iorw" ::: "memory");
#endif
}

static void command(uint32_t type, const uint32_t *payload, unsigned words,
                    uint32_t expected)
{
    unsigned index = available.index;

    request[0] = type;
    for (unsigned i = 0; i < words; ++i) {
        request[6 + i] = payload[i];
    }
    descriptors[0] = (struct Descriptor){
        (uintptr_t)request, (6 + words) * sizeof(*request), 1, 1,
    };
    descriptors[1] = (struct Descriptor){
        (uintptr_t)response, sizeof(response), 2, 0,
    };
    available.ring[index % QUEUE_SIZE] = 0;
    barrier();
    available.index = ++index;
    barrier();
    write_reg(0x50, 0);
    while (used.index != index) {
    }
    barrier();
    write_reg(0x64, 1);
    require(response[0] == expected);
}

static void transfer(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                     uint32_t stride, uint32_t resource)
{
    uint32_t offset = (y * stride + x) * sizeof(uint32_t);
    command(GPU_TRANSFER_TO_HOST_2D,
            (uint32_t[]){x, y, width, height, offset, 0, resource, 0},
            8, GPU_OK_NODATA);
}

static void flush(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                  uint32_t resource)
{
    command(GPU_RESOURCE_FLUSH, (uint32_t[]){x, y, width, height, resource, 0},
            6, GPU_OK_NODATA);
}

#ifndef CTRBOOT_TEST_INPUT_GRAPHICS
static void paint(uint32_t *pixels, uint32_t width, uint32_t stride,
                  const uint32_t colors[4])
{
    for (uint32_t y = 0; y < HEIGHT; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            pixels[y * stride + x] = colors[2 * (y >= 81) + (x >= width / 3)];
        }
    }
}

#endif

static void enable_scanout(uint32_t head, uint32_t width, uint32_t height)
{
    uint32_t resource = head + 1;

    command(GPU_RESOURCE_CREATE_2D,
            (uint32_t[]){resource, GPU_FORMAT_B8G8R8X8, width, height},
            4, GPU_OK_NODATA);
    command(GPU_RESOURCE_ATTACH_BACKING,
            (uint32_t[]){resource, 1, (uintptr_t)(backing + head * 400 * HEIGHT), 0,
                         width * height * sizeof(uint32_t), 0},
            6, GPU_OK_NODATA);
    transfer(0, 0, width, height, width, resource);
    command(GPU_SET_SCANOUT, (uint32_t[]){0, 0, width, height, head, resource},
            6, GPU_OK_NODATA);
    flush(0, 0, width, height, resource);
}

static void patch(uint32_t head, uint32_t x, uint32_t y, uint32_t stride,
                  uint32_t color)
{
    uint32_t resource = head + 1;
    uint32_t *pixels = backing + head * 400 * HEIGHT;

    for (uint32_t row = y; row < y + 11; ++row) {
        for (uint32_t column = x; column < x + 29; ++column) {
            pixels[row * stride + column] = color;
        }
    }
    transfer(x, y, 29, 11, stride, resource);
    flush(x, y, 29, 11, resource);
}

#ifndef CTRBOOT_TEST_INPUT_GRAPHICS
static uint64_t counter(void)
{
    uint64_t value;
    __asm__ volatile("mrrc p15, 1, %Q0, %R0, c14" : "=r"(value));
    return value;
}

static void wait_for_refresh(void)
{
    uint32_t frequency;
    __asm__ volatile("mrc p15, 0, %0, c14, c0, 0" : "=r"(frequency));
    uint64_t finish = counter() + frequency / 4;

    while (counter() < finish) {
    }
}

#endif

static uint32_t gpu_setup(void)
{
#if defined(__arm__)
    const uintptr_t base = 0x0a000000, stride = 0x200;
    const unsigned slots = 32;
#else
    const uintptr_t base = 0x10001000, stride = 0x1000;
    const unsigned slots = 8;
#endif
    for (uintptr_t slot = base; slot < base + slots * stride; slot += stride) {
        registers = (volatile uint32_t *)slot;
        if (read_reg(0x08) == 16) {
            break;
        }
    }
    require(read_reg(0x08) == 16);
    require(read_reg(0x04) == 2);
    uint32_t outputs = read_reg(0x108);
    require(outputs == 1 || outputs == 2);

    write_reg(0x70, 0);
    write_reg(0x70, 1);
    write_reg(0x70, 3);
    write_reg(0x24, 1);
    write_reg(0x20, 1);
    write_reg(0x70, 11);
    require(read_reg(0x70) == 11);

    write_reg(0x30, 0);
    require(read_reg(0x34) >= QUEUE_SIZE);
    write_reg(0x38, QUEUE_SIZE);
    write_reg(0x80, (uintptr_t)descriptors);
    write_reg(0x90, (uintptr_t)&available);
    write_reg(0xa0, (uintptr_t)&used);
    write_reg(0x44, 1);
    write_reg(0x70, 15);
    command(GPU_GET_DISPLAY_INFO, 0, 0, GPU_OK_DISPLAY_INFO);
    return outputs;
}

#ifdef CTRBOOT_TEST_INPUT_GRAPHICS
void guest_input_marker(uint32_t color)
{
    static int ready;

    if (!ready) {
        require(gpu_setup() == 1);
        enable_scanout(0, 400, HEIGHT);
        ready = 1;
    }
    patch(0, 0, 0, 400, color);
}
#else
void guest_main(void)
{
    uint32_t outputs = gpu_setup();

    require(response[6] == 0 && response[7] == 0 && response[8] == 400 &&
            response[9] == (outputs == 2 ? HEIGHT : 2 * HEIGHT) &&
            response[10] == 1);

    uint32_t patch_color = 0x214263;
    if (outputs == 2) {
        if (response[16] == 1) {
            require(response[12] == 40 && response[13] == HEIGHT &&
                    response[14] == 320 && response[15] == HEIGHT);
        } else {
            /* Stock headless QEMU starts with only the first scanout enabled. */
            require(response[12] == 0 && response[13] == 0 &&
                    response[14] == 0 && response[15] == 0 && response[16] == 0);
            patch_color = 0x315273;
        }
    }

    static const uint32_t top_colors[] = {0xff0000, 0x00ff00, 0x0000ff, 0xffff00};
    static const uint32_t bottom_colors[] = {0x00ffff, 0xff00ff, 0xffffff, 0x28140a};

    paint(backing, 400, 400, top_colors);
    if (outputs == 2) {
        paint(backing + 400 * HEIGHT, 320, 320, bottom_colors);
        enable_scanout(0, 400, HEIGHT);
        enable_scanout(1, 320, HEIGHT);
    } else {
        paint(backing + 400 * HEIGHT + 40, 320, 400, bottom_colors);
        enable_scanout(0, 400, 2 * HEIGHT);
    }

    wait_for_refresh();
    patch(0, 13, 17, 400, patch_color);
    if (outputs == 2) {
        patch(1, 13, 17, 320, patch_color);
    } else {
        patch(0, 53, HEIGHT + 17, 400, patch_color);
    }
}
#endif
