/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTR_SYSTEM_DISPLAY_SCALE_H
#define CTR_SYSTEM_DISPLAY_SCALE_H

#include <stdbool.h>
#include <stdint.h>

#include <pixman.h>

struct CtrScaleRect {
  int X, Y, Width, Height;
};

static inline void
ctr_scale_axis (int Start, int End, int Destination, pixman_fixed_t Scale,
                int *Offset, int *Length)
{
  /* Keep the outer pixel for nearest-neighbor sampling and fixed-point rounding. */
  int First = ((int64_t)Start * pixman_fixed_1) / Scale - 1;
  int Last = ((int64_t)End * pixman_fixed_1 + Scale - 1) / Scale + 1;
  First = First < 0 ? 0 : First;
  Last = Last > Destination ? Destination : Last;
  *Offset = First;
  *Length = Last - First;
}

static inline bool
ctr_scale_clip (struct CtrScaleRect *Rect, pixman_transform_t *Transform,
                int X, int Y, int Width, int Height, int DstWidth, int DstHeight,
                int Left, int Top, int Right, int Bottom)
{
  Left = Left > X ? Left - X : 0;
  Top = Top > Y ? Top - Y : 0;
  Right = Right - X < Width ? Right - X : Width;
  Bottom = Bottom - Y < Height ? Bottom - Y : Height;

  if (Left >= Right || Top >= Bottom) {
    return false;
  }

  pixman_fixed_t ScaleX = (int64_t)Width * pixman_fixed_1 / DstWidth;
  pixman_fixed_t ScaleY = (int64_t)Height * pixman_fixed_1 / DstHeight;
  if (ScaleX <= 0 || ScaleY <= 0) {
    return false;
  }
  pixman_transform_init_scale (Transform, ScaleX, ScaleY);
  Transform->matrix[0][2] = pixman_int_to_fixed (X);
  Transform->matrix[1][2] = pixman_int_to_fixed (Y);
  ctr_scale_axis (Left, Right, DstWidth, ScaleX, &Rect->X, &Rect->Width);
  ctr_scale_axis (Top, Bottom, DstHeight, ScaleY, &Rect->Y, &Rect->Height);
  return true;
}

#endif
