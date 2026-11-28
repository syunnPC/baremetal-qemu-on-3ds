/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <stddef.h>
#include <stdint.h>

void *
memcpy (void *Destination, const void *Source, size_t Size)
{
  unsigned char        *Out = Destination;
  const unsigned char  *In = Source;

  while (Size-- != 0) {
    *Out++ = *In++;
  }

  return Destination;
}

void *
memmove (void *Destination, const void *Source, size_t Size)
{
  unsigned char        *Out = Destination;
  const unsigned char  *In = Source;

  if ((uintptr_t)Out <= (uintptr_t)In) {
    while (Size-- != 0) {
      *Out++ = *In++;
    }
  } else {
    while (Size != 0) {
      --Size;
      Out[Size] = In[Size];
    }
  }

  return Destination;
}

void *
memset (void *Destination, int Value, size_t Size)
{
  unsigned char  *Out = Destination;

  while (Size-- != 0) {
    *Out++ = (unsigned char)Value;
  }

  return Destination;
}

int
memcmp (const void *First, const void *Second, size_t Size)
{
  const unsigned char  *Left = First;
  const unsigned char  *Right = Second;

  for ( ; Size != 0; --Size, ++Left, ++Right) {
    if (*Left != *Right) {
      return *Left - *Right;
    }
  }

  return 0;
}
