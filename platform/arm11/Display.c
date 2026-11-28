/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <CtrFramebufferHandoff.h>

#include "Display.h"

#define VRAM_BASE     0x18000000U
#define VRAM_END      0x18600000U
#define TOP_BYTES     (CTR_DISPLAY_TOP_WIDTH * CTR_DISPLAY_HEIGHT * 3U)
#define BOTTOM_BYTES  (CTR_DISPLAY_BOTTOM_WIDTH * CTR_DISPLAY_HEIGHT * 3U)

struct Scanout {
  uintptr_t  Buffers[4];
  unsigned   Count;
  unsigned   Width;
};

static struct Scanout  Top;
static struct Scanout  Bottom;

static bool
Overlap (uintptr_t First, size_t FirstSize, uintptr_t Second, size_t SecondSize)
{
  return First < Second + SecondSize && Second < First + FirstSize;
}

static bool
ValidScanout (const struct Scanout *Scanout, size_t Size)
{
  uintptr_t  Address;
  unsigned   Index;
  unsigned   Other;

  for (Index = 0; Index < Scanout->Count; ++Index) {
    Address = Scanout->Buffers[Index];
    if (Address < VRAM_BASE || Address > VRAM_END - Size) {
      return false;
    }

    for (Other = 0; Other < Index; ++Other) {
      if (Address != Scanout->Buffers[Other] &&
          Overlap (Address, Size, Scanout->Buffers[Other], Size)) {
        return false;
      }
    }
  }

  return true;
}

static void
Deduplicate (struct Scanout *Scanout)
{
  unsigned  Index;
  unsigned  Unique;
  unsigned  Other;

  for (Index = 0, Unique = 0; Index < Scanout->Count; ++Index) {
    for (Other = 0; Other < Unique; ++Other) {
      if (Scanout->Buffers[Index] == Scanout->Buffers[Other]) {
        break;
      }
    }

    if (Other == Unique) {
      Scanout->Buffers[Unique++] = Scanout->Buffers[Index];
    }
  }

  Scanout->Count = Unique;
}

void
ctr_display_init (void)
{
  const volatile uint32_t  *Handoff = (const volatile uint32_t *)(uintptr_t)MAILBOX_ADDRESS;
  unsigned                 Index;
  unsigned                 Other;

  Top.Count    = 0;
  Bottom.Count = 0;
  if (Handoff[0] != FRAMEBUFFERS_READY) {
    return;
  }

  /* Each set has a left eye, a right eye, and a bottom panel buffer. */
  Top = (struct Scanout) {
    .Buffers = { Handoff[1], Handoff[2], Handoff[4], Handoff[5] },
    .Count = 4,
    .Width = CTR_DISPLAY_TOP_WIDTH
  };
  Bottom = (struct Scanout) {
    .Buffers = { Handoff[3], Handoff[6] },
    .Count = 2,
    .Width = CTR_DISPLAY_BOTTOM_WIDTH
  };

  if (!ValidScanout (&Top, TOP_BYTES)) {
    Top.Count = 0;
  }

  if (!ValidScanout (&Bottom, BOTTOM_BYTES)) {
    Bottom.Count = 0;
  }

  for (Index = 0; Index < Top.Count; ++Index) {
    for (Other = 0; Other < Bottom.Count; ++Other) {
      if (Overlap (Top.Buffers[Index], TOP_BYTES, Bottom.Buffers[Other], BOTTOM_BYTES)) {
        Top.Count    = 0;
        Bottom.Count = 0;
        return;
      }
    }
  }

  Deduplicate (&Top);
  Deduplicate (&Bottom);
}

static const struct Scanout *
GetScanout (enum CtrDisplay Screen)
{
  switch (Screen) {
    case CTR_DISPLAY_TOP:
      return &Top;
    case CTR_DISPLAY_BOTTOM:
      return &Bottom;
    default:
      return NULL;
  }
}

static void
DrainWrites (void)
{
  __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" :: "r" (0) : "memory");
}

static uint32_t
Bgr (const uint8_t *Source)
{
  return (uint32_t)Source[0] | (uint32_t)Source[1] << 8 | (uint32_t)Source[2] << 16;
}

static void
StorePixel (volatile uint8_t *Dest, uint32_t Color)
{
  Dest[0] = Color;
  Dest[1] = Color >> 8;
  Dest[2] = Color >> 16;
}

struct PackedPixels {
  uint32_t First;
  uint32_t Second;
  uint32_t Third;
};

static struct PackedPixels
PackPixels (uint32_t A, uint32_t B, uint32_t C, uint32_t D)
{
  return (struct PackedPixels) { A | B << 24, B >> 8 | C << 16, C >> 16 | D << 8 };
}

static void
StoreWords (volatile uint8_t *Dest, struct PackedPixels Pixels)
{
  volatile uint32_t *Words = (volatile uint32_t *)Dest;
  Words[0] = Pixels.First;
  Words[1] = Pixels.Second;
  Words[2] = Pixels.Third;
}

static void
StorePixels (volatile uint8_t *Dest, struct PackedPixels Pixels)
{
  if (((uintptr_t)Dest & 3U) == 0) {
    StoreWords (Dest, Pixels);
  } else {
    StorePixel (Dest, Pixels.First);
    StorePixel (Dest + 3, Pixels.First >> 24 | Pixels.Second << 8);
    StorePixel (Dest + 6, Pixels.Second >> 16 | Pixels.Third << 16);
    StorePixel (Dest + 9, Pixels.Third >> 8);
  }
}

void
ctr_display_fill (enum CtrDisplay Screen, uint8_t Blue, uint8_t Green, uint8_t Red)
{
  const struct Scanout *Scanout = GetScanout (Screen);
  if (Scanout == NULL) {
    return;
  }

  uint32_t Color = (uint32_t)Blue | (uint32_t)Green << 8 | (uint32_t)Red << 16;
  struct PackedPixels Pixels = PackPixels (Color, Color, Color, Color);
  for (unsigned Index = 0; Index < Scanout->Count; ++Index) {
    volatile uint8_t *Dest = (volatile uint8_t *)Scanout->Buffers[Index];
    unsigned Count = Scanout->Width * CTR_DISPLAY_HEIGHT;
    while (Count != 0 && ((uintptr_t)Dest & 3U) != 0) {
      StorePixel (Dest, Color);
      Dest += 3;
      Count--;
    }
    for (; Count >= 4; Count -= 4, Dest += 12) {
      StoreWords (Dest, Pixels);
    }
    for (; Count != 0; Count--, Dest += 3) {
      StorePixel (Dest, Color);
    }
  }

  DrainWrites ();
}

bool
ctr_display_present_at (enum CtrDisplay Screen, unsigned Left, unsigned TopRow,
                        const uint8_t *Pixels, unsigned Width, unsigned Height,
                        size_t Stride)
{
  const struct Scanout  *Scanout = GetScanout (Screen);

  if (Scanout == NULL || Scanout->Count == 0 || Pixels == NULL || Width == 0 || Height == 0 ||
      Left >= Scanout->Width || TopRow >= CTR_DISPLAY_HEIGHT ||
      Width > Scanout->Width - Left || Height > CTR_DISPLAY_HEIGHT - TopRow ||
      Stride < Width * 4U ||
      (Height > 1 && Stride > (SIZE_MAX - Width * 4U) / (Height - 1))) {
    return false;
  }

  for (unsigned X = 0; X < Width; ++X) {
    size_t Offset = ((Left + X) * CTR_DISPLAY_HEIGHT + CTR_DISPLAY_HEIGHT - TopRow - Height) * 3U;
    const uint8_t *Column = Pixels + X * 4U;
    unsigned Y = Height;

    /* LCD scanout is column-major, with the bottom source row first. */
    while (Y != 0 && (Offset & 3U) != 0) {
      uint32_t Color = Bgr (Column + (--Y) * Stride);
      for (unsigned Index = 0; Index < Scanout->Count; ++Index) {
        StorePixel ((volatile uint8_t *)Scanout->Buffers[Index] + Offset, Color);
      }
      Offset += 3;
    }
    while (Y >= 4) {
      const uint8_t *Source = Column + (Y - 1) * Stride;
      struct PackedPixels Group = PackPixels (Bgr (Source), Bgr (Source - Stride),
                                              Bgr (Source - 2 * Stride),
                                              Bgr (Source - 3 * Stride));
      for (unsigned Index = 0; Index < Scanout->Count; ++Index) {
        StorePixels ((volatile uint8_t *)Scanout->Buffers[Index] + Offset, Group);
      }
      Offset += 12;
      Y -= 4;
    }
    while (Y != 0) {
      uint32_t Color = Bgr (Column + (--Y) * Stride);
      for (unsigned Index = 0; Index < Scanout->Count; ++Index) {
        StorePixel ((volatile uint8_t *)Scanout->Buffers[Index] + Offset, Color);
      }
      Offset += 3;
    }
  }

  DrainWrites ();
  return true;
}

bool
ctr_display_present (enum CtrDisplay Screen, const uint8_t *Pixels,
                     unsigned Width, unsigned Height, size_t Stride)
{
  return ctr_display_present_at (Screen, 0, 0, Pixels, Width, Height, Stride);
}
