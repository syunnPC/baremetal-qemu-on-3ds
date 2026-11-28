/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../system/host/DisplayScale.h"

static void
Check (int SurfaceWidth, int SurfaceHeight, int X, int Y, int W, int H,
       int PanelWidth, int PanelHeight, pixman_format_code_t Format,
       int DirtyX, int DirtyY, int DirtyW, int DirtyH, unsigned Limit)
{
  const int Stride = SurfaceWidth * 4;
  uint32_t *Source = calloc ((size_t)SurfaceWidth * SurfaceHeight, sizeof (*Source));
  uint32_t Panel[400 * 240] = { 0 };
  uint32_t Reference[400 * 240] = { 0 };
  uint32_t Scratch[400 * 240] = { 0 };

  assert (Source != NULL);
  for (int I = 0; I < SurfaceWidth * SurfaceHeight; I++) {
    Source[I] = (uint32_t)I * 0xc83c7157U;
  }
  pixman_image_t *Image = pixman_image_create_bits (Format, SurfaceWidth, SurfaceHeight,
                                                     Source, Stride);
  pixman_image_t *Expected = pixman_image_create_bits (PIXMAN_x8r8g8b8, PanelWidth,
                                                        PanelHeight, Reference, PanelWidth * 4);
  pixman_image_t *Current = pixman_image_create_bits (PIXMAN_x8r8g8b8, PanelWidth,
                                                       PanelHeight, Panel, PanelWidth * 4);
  assert (Image && Expected && Current);

  int DstW = PanelWidth, DstH = PanelHeight;
  if ((int64_t)W * DstH > (int64_t)H * DstW) {
    DstH = (int64_t)H * DstW / W;
  } else {
    DstW = (int64_t)W * DstH / H;
  }
  assert (DstW > 0 && DstH > 0);
  int MarginX = (PanelWidth - DstW) / 2, MarginY = (PanelHeight - DstH) / 2;
  pixman_transform_t Original;
  pixman_transform_init_scale (&Original, (int64_t)W * pixman_fixed_1 / DstW,
                               (int64_t)H * pixman_fixed_1 / DstH);
  Original.matrix[0][2] = pixman_int_to_fixed (X);
  Original.matrix[1][2] = pixman_int_to_fixed (Y);
  assert (pixman_image_set_transform (Image, &Original));
  pixman_image_composite32 (PIXMAN_OP_SRC, Image, NULL, Current,
                            0, 0, 0, 0, MarginX, MarginY, DstW, DstH);

  for (int Row = DirtyY; Row < DirtyY + DirtyH; Row++) {
    uint8_t *Bytes = (uint8_t *)Source + Row * Stride;
    int PixelBytes = PIXMAN_FORMAT_BPP (Format) / 8;
    memset (Bytes + DirtyX * PixelBytes, 0xe3, DirtyW * PixelBytes);
  }
  pixman_image_composite32 (PIXMAN_OP_SRC, Image, NULL, Expected,
                            0, 0, 0, 0, MarginX, MarginY, DstW, DstH);

  struct CtrScaleRect Clip;
  pixman_transform_t Transform;
  bool Visible = ctr_scale_clip (&Clip, &Transform, X, Y, W, H, DstW, DstH,
                                 DirtyX, DirtyY, DirtyX + DirtyW, DirtyY + DirtyH);
  if (Visible) {
    unsigned Pixels = Clip.Width * Clip.Height;
    assert (Pixels <= Limit);
    pixman_image_t *Partial = pixman_image_create_bits (PIXMAN_x8r8g8b8, Clip.Width,
                                                         Clip.Height, Scratch, Clip.Width * 4);
    assert (Partial && pixman_image_set_transform (Image, &Transform));
    pixman_image_composite32 (PIXMAN_OP_SRC, Image, NULL, Partial,
                              Clip.X, Clip.Y, 0, 0, 0, 0, Clip.Width, Clip.Height);
    pixman_image_unref (Partial);
    for (int Row = 0; Row < Clip.Height; Row++) {
      uint32_t *Destination = Panel + (MarginY + Clip.Y + Row) * PanelWidth + MarginX + Clip.X;
      memcpy (Destination, Scratch + Row * Clip.Width, Clip.Width * sizeof (*Panel));
    }
    printf ("%dx%d scaled to %dx%d copied %u of %d pixels\n",
            W, H, DstW, DstH, Pixels, DstW * DstH);
  } else {
    assert (Limit == 0);
  }

  assert (memcmp (Panel, Reference, (size_t)PanelWidth * PanelHeight * sizeof (*Panel)) == 0);
  pixman_image_unref (Current);
  pixman_image_unref (Expected);
  pixman_image_unref (Image);
  free (Source);
}

int
main (void)
{
  Check (720, 400, 0, 0, 720, 400, 400, 240, PIXMAN_x8r8g8b8, 9, 144, 9, 16, 110);
  Check (720, 400, 0, 0, 720, 400, 400, 240, PIXMAN_x8r8g8b8, 711, 384, 9, 16, 110);
  Check (720, 400, 0, 0, 720, 400, 400, 240, PIXMAN_x8r8g8b8, 0, 0, 720, 400, 88800);
  Check (640, 480, 64, 240, 512, 240, 320, 240, PIXMAN_r5g6b5, 59, 237, 19, 22, 230);
  Check (640, 480, 64, 240, 512, 240, 320, 240, PIXMAN_r5g6b5, 0, 0, 36, 22, 0);
  Check (320, 200, 0, 0, 320, 200, 400, 240, PIXMAN_x8r8g8b8, 0, 30, 12, 5, 160);
  Check (100, 150, 0, 0, 100, 150, 320, 240, PIXMAN_x8r8g8b8, 22, 10, 3, 4, 90);
  return 0;
}
