/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTR_ARM11_DISPLAY_H
#define CTR_ARM11_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CTR_DISPLAY_TOP_WIDTH     400U
#define CTR_DISPLAY_BOTTOM_WIDTH  320U
#define CTR_DISPLAY_HEIGHT        240U

enum CtrDisplay {
  CTR_DISPLAY_TOP,
  CTR_DISPLAY_BOTTOM
};

void ctr_display_init (void);
void ctr_display_fill (enum CtrDisplay Screen, uint8_t Blue, uint8_t Green, uint8_t Red);

/* Present a top-left-origin BGRX8888 image at the origin of a single screen. */
bool ctr_display_present (enum CtrDisplay Screen, const uint8_t *Pixels,
                          unsigned Width, unsigned Height, size_t Stride);

bool ctr_display_present_at (enum CtrDisplay Screen, unsigned Left, unsigned Top,
                             const uint8_t *Pixels, unsigned Width, unsigned Height,
                             size_t Stride);

#endif
