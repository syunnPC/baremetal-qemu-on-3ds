/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTRBOOT_BOOT_OPTIONS_H
#define CTRBOOT_BOOT_OPTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CTRBOOT_CONFIG_MAX_BYTES 4096U
#define CTRBOOT_KERNEL_PATH_MAX 255U
#define CTRBOOT_GUEST_MIN_MEMORY (1U * 1024U * 1024U)
#define CTRBOOT_GUEST_MAX_MEMORY (16U * 1024U * 1024U)

struct ctrboot_boot_options {
    uint32_t memory_bytes;
    char kernel[CTRBOOT_KERNEL_PATH_MAX + 1];
};

struct ctrboot_option_error {
    uint32_t line;
    uint32_t column;
    const char *message;
    bool unsupported;
};

int ctrboot_parse_boot_options(const char *text, size_t size,
                              struct ctrboot_boot_options *options,
                              struct ctrboot_option_error *error);

#endif
