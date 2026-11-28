/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/LoadedImage.h>

EFI_STATUS
CheckOpticalMedia (EFI_BOOT_SERVICES *Boot, EFI_HANDLE Image)
{
  EFI_GUID LoadedImageGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
  EFI_GUID BlockIoGuid = EFI_BLOCK_IO_PROTOCOL_GUID;
  EFI_GUID DevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;
  EFI_LOADED_IMAGE_PROTOCOL *Loaded;
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  EFI_DEVICE_PATH_PROTOCOL *Node;

  EFI_STATUS Status = Boot->HandleProtocol (Image, &LoadedImageGuid, (VOID **)&Loaded);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = Boot->HandleProtocol (Loaded->DeviceHandle, &BlockIoGuid, (VOID **)&BlockIo);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (!BlockIo->Media->LogicalPartition || BlockIo->Media->BlockSize != 2048) {
    return EFI_UNSUPPORTED;
  }
  Status = Boot->HandleProtocol (Loaded->DeviceHandle, &DevicePathGuid, (VOID **)&Node);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  while (Node->Type != END_DEVICE_PATH_TYPE) {
    if (Node->Type == MEDIA_DEVICE_PATH && Node->SubType == MEDIA_CDROM_DP) {
      return EFI_SUCCESS;
    }
    UINTN Length = Node->Length[0] | (Node->Length[1] << 8);
    if (Length < sizeof (*Node)) {
      break;
    }
    Node = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)Node + Length);
  }
  return EFI_UNSUPPORTED;
}

EFI_STATUS
CheckOpticalKeyboard (EFI_SYSTEM_TABLE *System, volatile UINT32 *Frame, BOOLEAN RedFirst)
{
  const UINT32 BlueFirst[] = {0x125a79, 0x467ab1};
  const UINT32 RedFirstColors[] = {0x795a12, 0xb17a46};
  const UINT32 *Colors = RedFirst ? RedFirstColors : BlueFirst;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL *Input = System->ConIn;

  if (Input == NULL) {
    return EFI_UNSUPPORTED;
  }
  for (UINTN Step = 0; Step < sizeof (BlueFirst) / sizeof (BlueFirst[0]); ++Step) {
    *Frame = Colors[Step];
    __asm__ volatile ("dsb sy" ::: "memory");
    for (;;) {
      UINTN Index;
      EFI_STATUS Status = System->BootServices->WaitForEvent (1, &Input->WaitForKey, &Index);
      if (EFI_ERROR (Status)) {
        return Status;
      }
      EFI_INPUT_KEY Key;
      Status = Input->ReadKeyStroke (Input, &Key);
      if (Status == EFI_NOT_READY) {
        continue;
      }
      if (EFI_ERROR (Status)) {
        return Status;
      }
      if (Key.UnicodeChar == L'\r') {
        break;
      }
    }
  }
  return EFI_SUCCESS;
}
