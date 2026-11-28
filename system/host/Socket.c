/* SPDX-License-Identifier: LGPL-2.1-or-later */

#include "qemu/osdep.h"
#include "io/channel-socket.h"
#include "qapi/error.h"
#include "qemu/module.h"

static void socket_unsupported(Error **errp)
{
    error_setg(errp, "Host sockets are unavailable on CTR boot");
}

QIOChannelSocket *qio_channel_socket_new(void)
{
    QIOChannelSocket *ioc = QIO_CHANNEL_SOCKET(object_new(TYPE_QIO_CHANNEL_SOCKET));

    ioc->fd = -1;
    return ioc;
}

QIOChannelSocket *qio_channel_socket_new_fd(int fd, Error **errp)
{
    socket_unsupported(errp);
    return NULL;
}

int qio_channel_socket_connect_sync(QIOChannelSocket *ioc, SocketAddress *addr,
                                    Error **errp)
{
    socket_unsupported(errp);
    return -1;
}

int qio_channel_socket_listen_sync(QIOChannelSocket *ioc, SocketAddress *addr,
                                   int num, Error **errp)
{
    socket_unsupported(errp);
    return -1;
}

int qio_channel_socket_dgram_sync(QIOChannelSocket *ioc, SocketAddress *local,
                                  SocketAddress *remote, Error **errp)
{
    socket_unsupported(errp);
    return -1;
}

static void socket_task_unsupported(QIOTask *task, gpointer opaque)
{
    Error *err = NULL;

    socket_unsupported(&err);
    qio_task_set_error(task, err);
}

static void socket_fail_async(QIOChannelSocket *ioc, QIOTaskFunc callback,
                              gpointer opaque, GDestroyNotify destroy,
                              GMainContext *context)
{
    QIOTask *task = qio_task_new(OBJECT(ioc), callback, opaque, destroy);

    qio_task_run_in_thread(task, socket_task_unsupported, NULL, NULL, context);
}

void qio_channel_socket_connect_async(QIOChannelSocket *ioc, SocketAddress *addr,
                                      QIOTaskFunc callback, gpointer opaque,
                                      GDestroyNotify destroy,
                                      GMainContext *context)
{
    socket_fail_async(ioc, callback, opaque, destroy, context);
}

void qio_channel_socket_listen_async(QIOChannelSocket *ioc, SocketAddress *addr,
                                     int num, QIOTaskFunc callback,
                                     gpointer opaque, GDestroyNotify destroy,
                                     GMainContext *context)
{
    socket_fail_async(ioc, callback, opaque, destroy, context);
}

void qio_channel_socket_dgram_async(QIOChannelSocket *ioc, SocketAddress *local,
                                    SocketAddress *remote, QIOTaskFunc callback,
                                    gpointer opaque, GDestroyNotify destroy,
                                    GMainContext *context)
{
    socket_fail_async(ioc, callback, opaque, destroy, context);
}

SocketAddress *qio_channel_socket_get_local_address(QIOChannelSocket *ioc,
                                                    Error **errp)
{
    socket_unsupported(errp);
    return NULL;
}

SocketAddress *qio_channel_socket_get_remote_address(QIOChannelSocket *ioc,
                                                     Error **errp)
{
    socket_unsupported(errp);
    return NULL;
}

QIOChannelSocket *qio_channel_socket_accept(QIOChannelSocket *ioc, Error **errp)
{
    socket_unsupported(errp);
    return NULL;
}

int qio_channel_socket_set_send_buffer(QIOChannelSocket *ioc, size_t size,
                                       Error **errp)
{
    socket_unsupported(errp);
    return -1;
}

static int socket_close(QIOChannel *ioc, Error **errp)
{
    return 0;
}

#if QEMU_VERSION_MAJOR < 10
static void socket_class_init(ObjectClass *klass, void *data)
#else
static void socket_class_init(ObjectClass *klass, const void *data)
#endif
{
    QIO_CHANNEL_CLASS(klass)->io_close = socket_close;
}

static const TypeInfo socket_type = {
    .name = TYPE_QIO_CHANNEL_SOCKET,
    .parent = TYPE_QIO_CHANNEL,
    .instance_size = sizeof(QIOChannelSocket),
    .class_init = socket_class_init,
};

static void socket_register_types(void)
{
    type_register_static(&socket_type);
}

type_init(socket_register_types);
