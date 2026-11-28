/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef CTR_SYSTEM_POLL_H
#define CTR_SYSTEM_POLL_H

#define POLLIN   0x001
#define POLLPRI  0x002
#define POLLOUT  0x004
#define POLLERR  0x008
#define POLLHUP  0x010
#define POLLNVAL 0x020

typedef unsigned long nfds_t;

struct pollfd {
  int   fd;
  short events;
  short revents;
};

int poll (struct pollfd *Fds, nfds_t Count, int Timeout);

#endif
