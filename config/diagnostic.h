/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTRBOOT_DIAGNOSTIC_H
#define CTRBOOT_DIAGNOSTIC_H

#include <stddef.h>
#include <stdint.h>

void ctrboot_diag_reset(void);
void ctrboot_diag_progress(const char *Text);
void ctrboot_diag_write(const char *Data, size_t Size);
void ctrboot_diag_line(const char *text);
void ctrboot_diag_hex(const char *label, uint32_t value);
void ctrboot_diag_dec(const char *label, uint32_t value);

#endif
