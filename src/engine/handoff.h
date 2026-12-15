/* handoff.h — the telnet ports' sockets kept over an exec of ourselves.
 *
 * An update and a restart from the page exec the program in place (the PID
 * stays). Without this, every telnet client — a logger, a cluster node, the
 * RBN Aggregator — lost its connection and many never come back on their
 * own (Dan, 2026-12-11: "upgradovat aplikaci tak, aby se nerozpadla telnet
 * připojení"). With it a feed being freed while the process is about to
 * exec (skim_handoff_arm) gives its listening socket and its clients' sockets
 * (a dup each); skim_handoff_export, right before execv, lets them through
 * the exec and names them in IONOSPOTTER_HANDOFF; the new process
 * (skim_handoff_init, early in main) takes them back by the same key: the
 * listener answers on the same port, every client stays logged in, sees no
 * greeting, and in the seconds of the restart only gets no spots. A
 * connection that comes in the meantime waits in the listener's queue.
 *
 * Another process may hold copies of what came over the exec (the AppImage
 * runtime: the process that waits for the program, or its FUSE server) — a
 * close() then sends no FIN, so a socket that came over is shut down before
 * it is closed (skim_handoff_shutdown); what nobody takes is shut down
 * too (skim_handoff_close_rest — also a listener: on Linux that ends its
 * listening for every copy).
 *
 * A crash, a restart by systemd or a supervisor (SKIM_SUPERVISED=1, exit
 * 75) and a reboot still drop the connections: nothing execs there.
 *
 * Keys: "<what>:<port>" ("telnet:7300", "srvtelnet::7300"), given with the
 * port actually bound — a port asked as 0 is never taken back.
 *
 * Threading: any thread (one lock).
 *
 * Part of IonoSpotter. GPL-3.0-or-later. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define SKIM_HANDOFF_ENV "IONOSPOTTER_HANDOFF"

/* Once, early in main: reads the environment (and unsets it), keeps each
 * socket named there that is one, marks them close-on-exec. */
void     skim_handoff_init(void);

/* The process will exec itself after its teardown: feeds freed from now on
 * give their sockets. */
void     skim_handoff_arm(void);
gboolean skim_handoff_armed(void);

/* key's listener from before the exec, else a new one on addr (NULL or ""
 * = every address, IPv6 with IPv4) and port (0 = any). Bound, listening,
 * blocking as GSocketListener wants it. */
GSocket *skim_handoff_listen(const char *key, const char *addr, guint16 port, GError **error);

typedef struct {
  GSocket *sock;                  /* owned by the array's free func         */
  char     login[32];             /* "" = it was at the prompt              */
} SkimHandoffClient;

/* key's clients from before the exec (NULL = none); free with
 * g_ptr_array_unref — the sockets the caller keeps it refs first. */
GPtrArray *skim_handoff_take_clients(const char *key);

/* Armed only (else nothing): a dup of s kept for the exec. */
void skim_handoff_give_listener(const char *key, GSocket *s);
void skim_handoff_give_client(const char *key, GSocket *s, const char *login);

/* Before a socket is closed: shut down (FIN even where another process
 * holds a copy), unless the process is armed — then its dup goes on. */
void skim_handoff_shutdown(GSocket *s);

/* After the feeds were made: what came over and nobody took. */
void skim_handoff_close_rest(void);

/* Right before execv: what was given (and what came and was not taken
 * yet) goes through the exec, named in the environment. Async-unsafe:
 * call it on the thread that execs, the others quiet. */
void skim_handoff_export(void);

/* How many sockets were taken back at this start (the log's line). */
guint skim_handoff_taken(void);

G_END_DECLS
