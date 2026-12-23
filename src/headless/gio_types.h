/* gio_types.h — GIO's socket, stream and task types registered, and their
 * classes made, on the main thread before any other thread starts.
 * Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
 *
 * GLib's type system deadlocks two threads that make types at once: one
 * initialises a class (holding the type system's class-init lock) whose
 * signals or properties name a type the other is registering at that very
 * moment (inside its g_once_init_enter), and the other, registering it,
 * adds an interface — g_type_add_interface_static wants the class-init lock.
 * Caught 2026-12-23 (CI's appimage job, then on hra3 in a loop of the
 * headless-mock gate: 1 start of ~30): the start after a restart from the
 * page hung for good — the main thread in skim_rbn_feed_new's
 * g_socket_service_new (GSocketListener's class: G_TYPE_SOCKET), the
 * extractors' comparison's thread in g_socket_client_connect_to_host → the
 * default proxy resolver → GNOME's proxy module → dconf → g_socket_get_type
 * → g_type_add_interface_static. A process that hangs there never says so:
 * no web page, no signal handler, and systemd waits for an exit that never
 * comes.
 *
 * So every program of ours that starts threads calls skim_gio_types_ready()
 * first: these types exist and their classes are made before any thread can
 * register them, and a later g_object_new() of one runs no class init. A
 * type a thread of ours makes (GIO's socket client, its proxy resolver's
 * modules) may still be registered on that thread — it waits for no class
 * of the main thread any more, which needs none of them.
 *
 * A new GIO object type made on the main thread while threads run (a
 * service, a listener, a stream) goes into the list. */
#ifndef SKIM_HD_GIO_TYPES_H
#define SKIM_HD_GIO_TYPES_H

#include <gio/gio.h>

static inline void skim_gio_types_ready(void) {
  /* interfaces: registered */
  const GType ifaces[] = {
    G_TYPE_INITABLE, G_TYPE_ASYNC_INITABLE, G_TYPE_ASYNC_RESULT, G_TYPE_SOCKET_CONNECTABLE,
    G_TYPE_DATAGRAM_BASED, G_TYPE_PROXY, G_TYPE_PROXY_RESOLVER, G_TYPE_POLLABLE_INPUT_STREAM,
    G_TYPE_POLLABLE_OUTPUT_STREAM, G_TYPE_SEEKABLE,
  };
  for (gsize i = 0; i < G_N_ELEMENTS(ifaces); i++) { g_type_ensure(ifaces[i]); }
  /* classes: registered and made — a class once made is never finalised
   * (static types), so the reference taken here is kept */
  const GType classes[] = {
    G_TYPE_CANCELLABLE, G_TYPE_TASK,
    G_TYPE_INET_ADDRESS, G_TYPE_INET_ADDRESS_MASK, G_TYPE_SOCKET_ADDRESS,
    G_TYPE_INET_SOCKET_ADDRESS, G_TYPE_PROXY_ADDRESS, G_TYPE_NETWORK_ADDRESS,
    G_TYPE_NETWORK_SERVICE, G_TYPE_SOCKET_ADDRESS_ENUMERATOR, G_TYPE_RESOLVER,
    G_TYPE_SOCKET, G_TYPE_SOCKET_CONNECTION, G_TYPE_TCP_CONNECTION,
    G_TYPE_SOCKET_LISTENER, G_TYPE_SOCKET_SERVICE, G_TYPE_THREADED_SOCKET_SERVICE,
    G_TYPE_SOCKET_CLIENT, G_TYPE_IO_STREAM, G_TYPE_INPUT_STREAM, G_TYPE_OUTPUT_STREAM,
    G_TYPE_FILTER_INPUT_STREAM, G_TYPE_BUFFERED_INPUT_STREAM, G_TYPE_DATA_INPUT_STREAM,
    G_TYPE_MEMORY_INPUT_STREAM, G_TYPE_MEMORY_OUTPUT_STREAM, G_TYPE_SUBPROCESS,
    G_TYPE_SUBPROCESS_LAUNCHER, G_TYPE_TLS_CERTIFICATE, G_TYPE_TLS_CONNECTION,
  };
  for (gsize i = 0; i < G_N_ELEMENTS(classes); i++) { g_type_class_ref(classes[i]); }
}

#endif
