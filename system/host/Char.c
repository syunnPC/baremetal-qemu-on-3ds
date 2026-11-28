/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu/module.h"
#include "chardev/char.h"

#include "Host.h"

static int
WriteConsole (Chardev *Device, const uint8_t *Data, int Size)
{
  (void)Device;
  if (Size > 0) {
    ctr_host_write_console ((const char *)Data, Size);
  }
  return Size;
}

static void
OpenConsole (Chardev *Device, ChardevBackend *Backend, bool *Opened, Error **Error)
{
  (void)Device;
  (void)Backend;
  (void)Error;
  *Opened = true;
}

static void
ParseConsole (QemuOpts *Options, ChardevBackend *Backend, Error **Error)
{
  (void)Error;
  ChardevStdio *Stdio = g_new0 (ChardevStdio, 1);
  Backend->type = CHARDEV_BACKEND_KIND_STDIO;
  Backend->u.stdio.data = Stdio;
  qemu_chr_parse_common (Options, qapi_ChardevStdio_base (Stdio));
}

static void
#if QEMU_VERSION_MAJOR < 10
ConsoleClass (ObjectClass *Class, void *Data)
#else
ConsoleClass (ObjectClass *Class, const void *Data)
#endif
{
  (void)Data;
  ChardevClass *Chardev = CHARDEV_CLASS (Class);
  Chardev->parse = ParseConsole;
  Chardev->open = OpenConsole;
  Chardev->chr_write = WriteConsole;
}

static const TypeInfo ConsoleType = {
  .name = TYPE_CHARDEV_STDIO,
  .parent = TYPE_CHARDEV,
  .instance_size = sizeof (Chardev),
  .class_init = ConsoleClass,
};

static void
RegisterConsole (void)
{
  type_register_static (&ConsoleType);
}

type_init (RegisterConsole);
