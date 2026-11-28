/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "Display.h"

void
CtrTcgMain (void)
{
  static const uint8_t Top[] = {
    1, 2, 3, 255, 4, 5, 6, 255, 0, 0, 0, 0,
    7, 8, 9, 255, 10, 11, 12, 255
  };
  static const uint8_t Bottom[] = {
    13, 14, 15, 255, 16, 17, 18, 255, 0, 0, 0, 0,
    19, 20, 21, 255, 22, 23, 24, 255
  };
  _Alignas (4) uint8_t Storage[1 + 9 * 17];
  uint8_t *Rect = Storage + 1;

  ctr_display_init ();
  if (ctr_display_present (CTR_DISPLAY_TOP, Top, 2, 2, 7) ||
      ctr_display_present (CTR_DISPLAY_BOTTOM, Bottom, 400, 2, 1600)) {
    return;
  }

  ctr_display_present (CTR_DISPLAY_TOP, Top, 2, 2, 12);
  ctr_display_fill (CTR_DISPLAY_BOTTOM, 37, 67, 97);
  ctr_display_present (CTR_DISPLAY_BOTTOM, Bottom, 2, 2, 12);
  for (unsigned Y = 0; Y < 9; ++Y) {
    for (unsigned X = 0; X < 4; ++X) {
      uint8_t *Pixel = Rect + Y * 17 + X * 4;
      Pixel[0] = 30 + X * 9 + Y;
      Pixel[1] = 70 + X + Y * 4;
      Pixel[2] = 190 - X * 11 - Y * 3;
      Pixel[3] = 0xEE;
    }
  }
  ctr_display_present_at (CTR_DISPLAY_TOP, 3, 5, Rect, 4, 9, 17);
  ctr_display_present_at (CTR_DISPLAY_BOTTOM, 3, 5, Rect, 4, 9, 17);
}
