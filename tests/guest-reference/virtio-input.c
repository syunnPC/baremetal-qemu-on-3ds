/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <stdbool.h>
#include <stdint.h>

enum { QueueSize = 16 };

struct Event {
    uint16_t type, code;
    uint32_t value;
};

struct InputQueue {
    volatile uint32_t *reg;
    struct {
        uint64_t address;
        uint32_t length;
        uint16_t flags, next;
    } descriptors[QueueSize] __attribute__((aligned(16)));
    struct {
        uint16_t flags;
        volatile uint16_t index;
        uint16_t ring[QueueSize];
    } available;
    struct {
        uint16_t flags;
        volatile uint16_t index;
        uint32_t ring[QueueSize][2];
    } used;
    struct Event events[QueueSize];
    uint16_t received;
};

static struct InputQueue keyboard, tablet;

void guest_input_marker(uint32_t color);

static void print(const char *line)
{
#if defined(__arm__)
    volatile uint32_t *uart = (volatile uint32_t *)0x09000000;
    for (; *line; ++line) {
        while (uart[6] & (1 << 5)) {
        }
        uart[0] = (uint8_t)*line;
    }
#else
    volatile uint8_t *uart = (volatile uint8_t *)0x10000000;
    for (; *line; ++line) {
        while (!(uart[5] & (1 << 5))) {
        }
        uart[0] = (uint8_t)*line;
    }
#endif
}

static void require(bool condition)
{
    if (!condition) {
        print("VIRTIO INPUT FAILED\n");
        for (;;) {
        }
    }
}

static void barrier(void)
{
#if defined(__arm__)
    __asm__ volatile("dmb sy" ::: "memory");
#else
    __asm__ volatile("fence iorw, iorw" ::: "memory");
#endif
}

static void setup(struct InputQueue *input)
{
    volatile uint32_t *reg = input->reg;

    require(reg[0x04 / 4] == 2);
    reg[0x70 / 4] = 0;
    reg[0x70 / 4] = 1;
    reg[0x70 / 4] = 3;
    reg[0x24 / 4] = 1;
    reg[0x20 / 4] = 1;
    reg[0x70 / 4] = 11;
    require(reg[0x70 / 4] == 11);
    reg[0x30 / 4] = 0;
    require(reg[0x34 / 4] >= QueueSize);
    reg[0x38 / 4] = QueueSize;
    reg[0x80 / 4] = (uintptr_t)input->descriptors;
    reg[0x90 / 4] = (uintptr_t)&input->available;
    reg[0xa0 / 4] = (uintptr_t)&input->used;
    reg[0x44 / 4] = 1;

    for (unsigned i = 0; i < QueueSize; ++i) {
        input->descriptors[i].address = (uintptr_t)&input->events[i];
        input->descriptors[i].length = sizeof(struct Event);
        input->descriptors[i].flags = 2;
        input->available.ring[i] = i;
    }
    barrier();
    input->available.index = QueueSize;
    reg[0x70 / 4] = 15;
    reg[0x50 / 4] = 0;
}

static bool receive(struct InputQueue *input, struct Event *event)
{
    if (input->received == input->used.index) {
        return false;
    }
    barrier();
    unsigned slot = input->received++ % QueueSize;
    unsigned id = input->used.ring[slot][0];
    require(id < QueueSize && input->used.ring[slot][1] == sizeof(*event));
    *event = input->events[id];
    input->available.ring[input->available.index % QueueSize] = id;
    barrier();
    input->available.index++;
    input->reg[0x64 / 4] = 1;
    input->reg[0x50 / 4] = 0;
    return true;
}

void guest_main(void)
{
#if defined(__arm__)
    const uintptr_t base = 0x0a000000, stride = 0x200;
    const unsigned slots = 32;
#else
    const uintptr_t base = 0x10001000, stride = 0x1000;
    const unsigned slots = 8;
#endif
    for (unsigned i = 0; i < slots; ++i) {
        volatile uint32_t *reg = (volatile uint32_t *)(base + i * stride);
        if (reg[0x08 / 4] != 18) {
            continue;
        }
        volatile uint8_t *config = (volatile uint8_t *)reg + 0x100;
        config[0] = 0x11; /* Event capabilities */
        config[1] = 3; /* Absolute axes */
        if (config[2]) {
            tablet.reg = reg;
        } else {
            keyboard.reg = reg;
        }
    }
    require(keyboard.reg != 0 && tablet.reg != 0);
    setup(&keyboard);
    setup(&tablet);
    guest_input_marker(0x125a79);
    print("VIRTIO INPUT READY\n");

    bool key_down = false, button_down = false;
    for (;;) {
        struct Event event;
        if (receive(&keyboard, &event) && event.type == 1 && event.code == 30) {
            if (event.value == 1) {
                key_down = true;
            } else if (event.value == 0 && key_down) {
                print("VIRTIO KEYBOARD PASS\n");
                key_down = false;
            }
        }
        if (receive(&tablet, &event) && event.type == 1 && event.code == 273) {
            if (event.value == 1) {
                button_down = true;
                guest_input_marker(0x467ab1);
                print("VIRTIO POINTER DOWN\n");
            } else if (event.value == 0 && button_down) {
                guest_input_marker(0x137519);
                print("VIRTIO POINTER PASS\n");
                button_down = false;
            }
        }
    }
}
