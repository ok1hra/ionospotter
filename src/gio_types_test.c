/* gio_types_test.c — gate gio-types: skim_gio_types_ready() makes the
 * classes before any thread can (gio_types.h), so the main thread's
 * g_socket_service_new() and a thread's g_socket_client_connect_to_host()
 * at the same moment never deadlock in GLib's type system.
 *
 * Each try is a fresh process (a type is registered once a process): a
 * thread connects to a closed port through a GSocketClient (its proxy
 * resolver loads GIO's modules) while the main thread makes a socket service
 * and a socket. "warm" calls skim_gio_types_ready() first: every one of
 * them must end — a hung one is killed by its alarm. "cold" does not: how
 * many hang is only said (the race is GLib's, and rare).
 *
 *   ionospotter-gio-types-test [TRIES]
 *
 * Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA. */
#include "headless/gio_types.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static gpointer connect_thread(gpointer user) {
  (void)user;
  GSocketClient *c = g_socket_client_new();
  GSocketConnection *k = g_socket_client_connect_to_host(c, "127.0.0.1", 9, NULL, NULL);
  g_clear_object(&k);
  g_object_unref(c);
  return NULL;
}

static int child(gboolean warm) {
  alarm(3);                                       /* a deadlock: SIGALRM ends it */
  if (warm) { skim_gio_types_ready(); }
  GThread *t[3];
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) { t[i] = g_thread_new("connect", connect_thread, NULL); }
  /* the main thread's class init somewhere in the threads' first 20 ms —
   * where their proxy resolver's modules register GSocket (a pid's own) */
  g_usleep((gulong)(((guint)getpid() * 7919u) % 20000u));
  GSocketService *s = g_socket_service_new();
  GSocket *so = g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, NULL);
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) { g_thread_join(t[i]); }
  g_clear_object(&so);
  g_object_unref(s);
  return 0;
}

/* tries of one kind: how many ended (0), hung (the alarm) or failed otherwise */
static void run(const char *self, const char *kind, int n, int *ok, int *hung, int *bad) {
  *ok = *hung = *bad = 0;
  for (int i = 0; i < n; i++) {
    const pid_t p = fork();
    if (p == 0) {
      execl(self, self, "child", kind, (char *)NULL);
      _exit(127);
    }
    int st = 0;
    while (waitpid(p, &st, 0) < 0) { }
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) { (*ok)++; }
    else if (WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM) { (*hung)++; }
    else { (*bad)++; }
  }
}

int main(int argc, char **argv) {
  if (argc >= 3 && strcmp(argv[1], "child") == 0) { return child(strcmp(argv[2], "warm") == 0); }
  const int n = argc >= 2 ? atoi(argv[1]) : 150;
  int fails = 0;

  /* 1. the classes are made: a g_object_new() later runs no class init */
  skim_gio_types_ready();
  const GType made[] = { G_TYPE_SOCKET, G_TYPE_SOCKET_LISTENER, G_TYPE_SOCKET_SERVICE,
                         G_TYPE_SOCKET_CLIENT, G_TYPE_SOCKET_CONNECTION, G_TYPE_INET_SOCKET_ADDRESS,
                         G_TYPE_NETWORK_ADDRESS, G_TYPE_TASK, G_TYPE_SUBPROCESS };
  guint peek = 0;
  for (gsize i = 0; i < G_N_ELEMENTS(made); i++) { peek += g_type_class_peek(made[i]) != NULL; }
  const gboolean c1 = peek == G_N_ELEMENTS(made);
  printf("  %s  skim_gio_types_ready makes the classes (%u of %zu)\n", c1 ? "ok  " : "FAIL", peek,
         G_N_ELEMENTS(made));
  fails += !c1;

  /* 2. fresh processes: the main thread's service against threads' clients */
  char *self = g_file_read_link("/proc/self/exe", NULL);
  int wo, wh, wb, co, ch, cb;
  run(self, "warm", n, &wo, &wh, &wb);
  run(self, "cold", n, &co, &ch, &cb);
  const gboolean c2 = wo == n;
  printf("  %s  %d fresh processes with the types made first: %d ended, %d hung, %d failed\n",
         c2 ? "ok  " : "FAIL", n, wo, wh, wb);
  printf("  (without: %d ended, %d hung, %d failed — GLib's race, only said)\n", co, ch, cb);
  fails += !c2;
  g_free(self);
  if (fails) {
    printf("FAIL (%d)\n", fails);
    return 1;
  }
  printf("PASS\n");
  return 0;
}
