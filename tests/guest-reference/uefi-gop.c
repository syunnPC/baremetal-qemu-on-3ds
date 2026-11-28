/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <Uefi.h>
#include <Guid/Acpi.h>
#include <IndustryStandard/Acpi20.h>
#include <Protocol/GraphicsOutput.h>

#ifdef CTRBOOT_TEST_OPTICAL
EFI_STATUS CheckOpticalMedia (EFI_BOOT_SERVICES *Boot, EFI_HANDLE Image);
EFI_STATUS CheckOpticalKeyboard (EFI_SYSTEM_TABLE *System, volatile UINT32 *Frame, BOOLEAN RedFirst);
#endif

enum {
  Width = 400,
  Height = 480,
  PanelHeight = Height / 2,
  TouchWidth = 320
};

static BOOLEAN
ValidChecksum (const VOID *Table, UINT32 Size)
{
  const UINT8 *Bytes = Table;
  UINT8 Sum = 0;
  for (UINT32 Index = 0; Index < Size; ++Index) {
    Sum += Bytes[Index];
  }
  return Sum == 0;
}

static BOOLEAN
ValidTable (const EFI_ACPI_DESCRIPTION_HEADER *Table)
{
  return Table->Length >= sizeof (*Table) && Table->Length <= 65536 &&
         ValidChecksum (Table, Table->Length);
}

static BOOLEAN
HasArmAcpi (EFI_SYSTEM_TABLE *System)
{
  static const EFI_GUID Guid = EFI_ACPI_TABLE_GUID;
  const EFI_ACPI_2_0_ROOT_SYSTEM_DESCRIPTION_POINTER *Root = NULL;
  for (UINTN Index = 0; Index < System->NumberOfTableEntries; ++Index) {
    const EFI_CONFIGURATION_TABLE *Config = &System->ConfigurationTable[Index];
    const UINT8 *Actual = (const UINT8 *)&Config->VendorGuid;
    const UINT8 *Expected = (const UINT8 *)&Guid;
    UINTN Byte = 0;
    while (Byte < sizeof (Guid) && Actual[Byte] == Expected[Byte]) {
      ++Byte;
    }
    if (Byte == sizeof (Guid)) {
      Root = Config->VendorTable;
      break;
    }
  }
  if (Root == NULL || Root->Signature != EFI_ACPI_2_0_ROOT_SYSTEM_DESCRIPTION_POINTER_SIGNATURE ||
      Root->Revision < 2 || Root->Length != sizeof (*Root) ||
      !ValidChecksum (Root, OFFSET_OF (EFI_ACPI_2_0_ROOT_SYSTEM_DESCRIPTION_POINTER, Length)) ||
      !ValidChecksum (Root, Root->Length) || Root->XsdtAddress == 0 ||
      (UINTN)Root->XsdtAddress != Root->XsdtAddress) {
    return FALSE;
  }

  const EFI_ACPI_DESCRIPTION_HEADER *Xsdt = (const VOID *)(UINTN)Root->XsdtAddress;
  if (Xsdt->Signature != EFI_ACPI_2_0_EXTENDED_SYSTEM_DESCRIPTION_TABLE_SIGNATURE ||
      !ValidTable (Xsdt) || (Xsdt->Length - sizeof (*Xsdt)) % sizeof (UINT64) != 0) {
    return FALSE;
  }

  const UINT32 *Entries = (const UINT32 *)(Xsdt + 1);
  UINT32 Count = (Xsdt->Length - sizeof (*Xsdt)) / sizeof (UINT64);
  BOOLEAN Fadt = FALSE;
  BOOLEAN Madt = FALSE;
  BOOLEAN Gtdt = FALSE;
  for (UINT32 Index = 0; Index < Count; ++Index) {
    if (Entries[2 * Index] == 0 || Entries[2 * Index + 1] != 0) {
      return FALSE;
    }
    const EFI_ACPI_DESCRIPTION_HEADER *Table = (const VOID *)(UINTN)Entries[2 * Index];
    if (!ValidTable (Table)) {
      return FALSE;
    }
    switch (Table->Signature) {
      case EFI_ACPI_2_0_FIXED_ACPI_DESCRIPTION_TABLE_SIGNATURE:
        Fadt = Table->Revision >= 5;
        break;
      case EFI_ACPI_2_0_MULTIPLE_APIC_DESCRIPTION_TABLE_SIGNATURE:
        Madt = TRUE;
        break;
      case SIGNATURE_32 ('G', 'T', 'D', 'T'):
        Gtdt = TRUE;
        break;
    }
  }
  return Fadt && Madt && Gtdt;
}

static EFI_GRAPHICS_OUTPUT_PROTOCOL *
FindGraphics (EFI_BOOT_SERVICES *Boot)
{
  EFI_GUID Guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Graphics;

  if (EFI_ERROR (Boot->LocateProtocol (&Guid, NULL, (VOID **)&Graphics))) {
    return NULL;
  }
  for (UINT32 Mode = 0; Mode < Graphics->Mode->MaxMode; ++Mode) {
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
    UINTN Size;

    if (EFI_ERROR (Graphics->QueryMode (Graphics, Mode, &Size, &Info))) {
      continue;
    }
    BOOLEAN Matches = Size >= sizeof (*Info) &&
                      Info->HorizontalResolution == Width &&
                      Info->VerticalResolution == Height &&
                      (Info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ||
                       Info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor);
    Boot->FreePool (Info);
    if (Matches && !EFI_ERROR (Graphics->SetMode (Graphics, Mode))) {
      return Graphics;
    }
  }
  return NULL;
}

static EFI_STATUS
ExitFirmware (EFI_BOOT_SERVICES *Boot, EFI_HANDLE Image)
{
  static EFI_MEMORY_DESCRIPTOR Map[512];
  UINTN Key;
  UINTN DescriptorSize;
  UINT32 Version;
  EFI_STATUS Status;

  do {
    UINTN Size = sizeof (Map);
    Status = Boot->GetMemoryMap (&Size, Map, &Key, &DescriptorSize, &Version);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Status = Boot->ExitBootServices (Image, Key);
  } while (Status == EFI_INVALID_PARAMETER);

  return Status;
}

static void
DrawPanel (volatile UINT32 *Frame, UINTN Stride, UINTN PanelWidth,
           BOOLEAN RedFirst, const UINT32 Colors[4])
{
  for (UINTN Y = 0; Y < PanelHeight; ++Y) {
    for (UINTN X = 0; X < PanelWidth; ++X) {
      UINT32 Color = Colors[2 * (Y >= 81) + (X >= PanelWidth / 3)];
      if (X >= 13 && X < 42 && Y >= 17 && Y < 28) {
        Color = 0x214263;
      }
      if (RedFirst) {
        Color = ((Color & 0xff) << 16) | (Color & 0xff00) | (Color >> 16);
      }
      Frame[Y * Stride + X] = Color;
    }
  }
}

EFI_STATUS EFIAPI
UefiMain (EFI_HANDLE Image, EFI_SYSTEM_TABLE *System)
{
  static const UINT32 TopColors[] = {0xff0000, 0x00ff00, 0x0000ff, 0xffff00};
  static const UINT32 BottomColors[] = {0x00ffff, 0xff00ff, 0xffffff, 0x28140a};
  EFI_BOOT_SERVICES *Boot = System->BootServices;
#ifdef CTRBOOT_TEST_OPTICAL
  EFI_STATUS MediaStatus = CheckOpticalMedia (Boot, Image);
  if (EFI_ERROR (MediaStatus)) {
    return MediaStatus;
  }
#endif

  if (!HasArmAcpi (System)) {
    System->ConOut->OutputString (System->ConOut, L"\r\nARM UEFI ACPI MISSING OR INVALID\r\n");
    return EFI_DEVICE_ERROR;
  }
  System->ConOut->OutputString (System->ConOut, L"\r\nARM UEFI ACPI PASS\r\n");

  EFI_GRAPHICS_OUTPUT_PROTOCOL *Graphics = FindGraphics (Boot);

  if (Graphics == NULL) {
    return EFI_UNSUPPORTED;
  }

  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode = Graphics->Mode;
  UINTN Stride = Mode->Info->PixelsPerScanLine;
  BOOLEAN RedFirst = Mode->Info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor;
  if (Mode->FrameBufferBase == 0 || (UINTN)Mode->FrameBufferBase != Mode->FrameBufferBase ||
      Stride < Width || Mode->FrameBufferSize / sizeof (UINT32) / Height < Stride) {
    return EFI_DEVICE_ERROR;
  }
  volatile UINT32 *Frame = (volatile UINT32 *)(UINTN)Mode->FrameBufferBase;

#ifdef CTRBOOT_TEST_OPTICAL
  EFI_STATUS KeyboardStatus = CheckOpticalKeyboard (System, Frame, RedFirst);
  if (EFI_ERROR (KeyboardStatus)) {
    return KeyboardStatus;
  }
#endif

  EFI_STATUS Status = ExitFirmware (Boot, Image);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  DrawPanel (Frame, Stride, Width, RedFirst, TopColors);
  DrawPanel (Frame + PanelHeight * Stride + (Width - TouchWidth) / 2,
             Stride, TouchWidth, RedFirst, BottomColors);
  __asm__ volatile ("dsb sy" ::: "memory");
  for (;;) {
    __asm__ volatile ("wfi");
  }
}
