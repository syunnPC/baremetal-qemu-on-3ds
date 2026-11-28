/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <stdint.h>

enum {
    QUEUE_SIZE = 4,
    SECTOR_SIZE = 512,
    TEST_SECTOR = 17,
    VIRTIO_BLK = 2,
    DESC_NEXT = 1,
    DESC_WRITE = 2,
    ACKNOWLEDGE = 1,
    DRIVER = 2,
    DRIVER_OK = 4,
    FEATURES_OK = 8,
    VIRTIO_BLK_F_RO = 1 << 5,
};

struct Descriptor {
    uint64_t address;
    uint32_t length;
    uint16_t flags;
    uint16_t next;
};

static struct Descriptor descriptors[QUEUE_SIZE] __attribute__((aligned(16)));
static struct {
    uint16_t flags;
    volatile uint16_t index;
    uint16_t ring[QUEUE_SIZE];
} available __attribute__((aligned(2)));
static struct {
    uint16_t flags;
    volatile uint16_t index;
    uint32_t ring[QUEUE_SIZE][2];
} used __attribute__((aligned(4)));
static struct {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
} request;
static volatile uint8_t status;
static volatile uint8_t data[SECTOR_SIZE];

static void print(const char *text)
{
    volatile uint32_t *uart = (void *)0x09000000;

    for (; *text; ++text) {
        while (uart[0x18 / 4] & (1 << 5)) {
        }
        uart[0] = *text;
    }
}

static void require(int condition, const char *message)
{
    if (!condition) {
        print(message);
        for (;;) {
            __asm__ volatile("wfi");
        }
    }
}

static void barrier(void)
{
    __asm__ volatile("dmb sy" ::: "memory");
}

static uint32_t enable_normal_ram(void)
{
    static uint32_t sections[4096] __attribute__((aligned(16384)));
    const uint32_t section = 2;
    const uint32_t normal_noncached = 1 << 12;
    uint32_t control;

    sections[0x000] = 0x00000000 | section | normal_noncached; /* pflash */
    sections[0x090] = 0x09000000 | section;                    /* PL011 */
    sections[0x401] = 0x40100000 | section | normal_noncached; /* stack and data */

    __asm__ volatile(
        "dsb sy\n"
        "mcr p15, 0, %[zero], c2, c0, 2\n"  /* TTBCR */
        "mcr p15, 0, %[table], c2, c0, 0\n" /* TTBR0 */
        "mcr p15, 0, %[manager], c3, c0, 0\n" /* DACR, domain 0 as manager */
        "mcr p15, 0, %[zero], c8, c7, 0\n" /* invalidate TLB */
        "dsb sy\n"
        "isb"
        :: [zero] "r"(0), [table] "r"(sections), [manager] "r"(3) : "memory");
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(control));

    /* Enable translation and clear alignment checking. */
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 0\nisb"
                     :: "r"((control | 1u) & ~(1u << 1)) : "memory");
    return control;
}

static void check_unaligned_word(void)
{
    static volatile uint8_t bytes[8] __attribute__((aligned(4)));
    const uint32_t stored = 0x78563412;
    uint32_t loaded;

    /* ARMv7 permits unaligned LDR/STR on Normal memory with SCTLR.A clear. */
    uint32_t control = enable_normal_ram();

    for (unsigned index = 0; index < sizeof(bytes); ++index) {
        bytes[index] = 0xa5;
    }
    __asm__ volatile("str %0, [%1, #2]" :: "r"(stored), "r"(bytes) : "memory");
    for (unsigned index = 0; index < sizeof(bytes); ++index) {
        uint8_t expected = 0xa5;

        if (index >= 2 && index < 6) {
            expected = stored >> (8 * (index - 2));
        }
        require(bytes[index] == expected, "ARM UNALIGNED STORE FAIL\n");
    }
    __asm__ volatile("ldr %0, [%1, #2]" : "=r"(loaded) : "r"(bytes) : "memory");
    require(loaded == stored, "ARM UNALIGNED LOAD FAIL\n");
    __asm__ volatile("dsb sy\nmcr p15, 0, %0, c1, c0, 0\nisb"
                     :: "r"(control) : "memory");
    print("ARM UNALIGNED WORD PASS\n");
}

void pflash_main(void)
{
    volatile uint32_t *reg = 0;

    print("ARM PFLASH RESET\n");
    check_unaligned_word();

#ifdef CTRBOOT_TEST_UPPER
    static const uintptr_t addresses[] = {0x40208000, 0x44008000, 0x47fff000};
    static const uint32_t words[] = {0x19832475, 0xc954e602, 0xfeab800e};

    for (unsigned index = 0; index < 3; ++index) {
        *(volatile uint32_t *)addresses[index] = words[index];
    }
    barrier();
    for (unsigned index = 0; index < 3; ++index) {
        require(*(volatile uint32_t *)addresses[index] == words[index], "ARM UPPER RAM FAIL\n");
    }
    print("ARM UPPER RAM PASS\n");
#endif
    for (uintptr_t base = 0x0a000000; base < 0x0a004000; base += 0x200) {
        volatile uint32_t *candidate = (void *)base;

        if (candidate[0] == 0x74726976 && candidate[1] == 2 &&
            candidate[2] == VIRTIO_BLK) {
            reg = candidate;
            break;
        }
    }
    require(reg != 0, "VIRTIO BLK MISSING\n");

    reg[0x70 / 4] = 0;
    reg[0x70 / 4] = ACKNOWLEDGE;
    reg[0x70 / 4] = ACKNOWLEDGE | DRIVER;
    reg[0x14 / 4] = 0;
    require(reg[0x10 / 4] & VIRTIO_BLK_F_RO, "VIRTIO BLK NOT READ ONLY\n");
    reg[0x24 / 4] = 0;
    reg[0x20 / 4] = VIRTIO_BLK_F_RO;
    reg[0x14 / 4] = 1;
    require(reg[0x10 / 4] & 1, "VIRTIO BLK VERSION INVALID\n");
    reg[0x24 / 4] = 1;
    reg[0x20 / 4] = 1;
    reg[0x70 / 4] = ACKNOWLEDGE | DRIVER | FEATURES_OK;
    require(reg[0x70 / 4] & FEATURES_OK, "VIRTIO BLK FEATURES FAILED\n");

    reg[0x30 / 4] = 0;
    require(reg[0x44 / 4] == 0 && reg[0x34 / 4] >= QUEUE_SIZE, "VIRTIO BLK QUEUE INVALID\n");
    reg[0x38 / 4] = QUEUE_SIZE;
    reg[0x80 / 4] = (uintptr_t)descriptors;
    reg[0x84 / 4] = 0;
    reg[0x90 / 4] = (uintptr_t)&available;
    reg[0x94 / 4] = 0;
    reg[0xa0 / 4] = (uintptr_t)&used;
    reg[0xa4 / 4] = 0;
    reg[0x44 / 4] = 1;
    reg[0x70 / 4] = ACKNOWLEDGE | DRIVER | FEATURES_OK | DRIVER_OK;

    request.sector = TEST_SECTOR;
    status = 0xff;
    descriptors[0] = (struct Descriptor){(uintptr_t)&request, sizeof(request), DESC_NEXT, 1};
    descriptors[1] = (struct Descriptor){(uintptr_t)data, sizeof(data), DESC_NEXT | DESC_WRITE, 2};
    descriptors[2] = (struct Descriptor){(uintptr_t)&status, sizeof(status), DESC_WRITE, 0};
    barrier();
    available.index = 1;
    barrier();
    reg[0x50 / 4] = 0;
    while (used.index == 0) {
    }
    barrier();
    require(used.index == 1 && used.ring[0][0] == 0 && used.ring[0][1] == SECTOR_SIZE + 1 &&
            status == 0, "VIRTIO BLK READ FAILED\n");
    reg[0x64 / 4] = 1;
    for (unsigned index = 0; index < SECTOR_SIZE; ++index) {
        require(data[index] == (uint8_t)(index * 37 + (index >> 8) * 11 + 0x5d),
                "VIRTIO BLK DATA INVALID\n");
    }
    print("VIRTIO BLK SECTOR 17 PASS\n");
}
