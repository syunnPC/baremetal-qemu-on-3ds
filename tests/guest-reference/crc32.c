/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>

#if defined(__arm__)
#define UART_DATA (*(volatile uint32_t *)0x09000000)
#else
#define UART_DATA (*(volatile uint8_t *)0x10000000)
#endif

static volatile uint8_t Input[] = "123456789";

static void GuestExit(void)
{
    const uintptr_t Block[] = { 0x20026, 0 };
#if defined(__arm__)
    register uintptr_t Operation __asm__("r0") = 0x20;
    register const uintptr_t *Argument __asm__("r1") = Block;
    __asm__ volatile ("svc #0x123456" : "+r" (Operation) : "r" (Argument) : "memory");
#else
    register uintptr_t Operation __asm__("a0") = 0x20;
    register const uintptr_t *Argument __asm__("a1") = Block;
    __asm__ volatile (
        ".balign 16\n"
        ".option push\n"
        ".option norvc\n"
        "slli x0, x0, 31\n"
        "ebreak\n"
        "srai x0, x0, 7\n"
        ".option pop"
        : "+r" (Operation) : "r" (Argument) : "memory");
#endif
}

void guest_main(void)
{
    static const char Hex[] = "0123456789abcdef";
    uint32_t Crc = UINT32_MAX;

    for (unsigned Index = 0; Index < sizeof(Input) - 1; ++Index) {
        Crc ^= Input[Index];
        for (unsigned Bit = 0; Bit < 8; ++Bit) {
            Crc = (Crc >> 1) ^ ((0u - (Crc & 1u)) & 0xedb88320u);
        }
    }
    Crc ^= UINT32_MAX;

    for (int Shift = 28; Shift >= 0; Shift -= 4) {
        UART_DATA = Hex[(Crc >> Shift) & 0xf];
    }
    UART_DATA = '\n';
    GuestExit();
}
