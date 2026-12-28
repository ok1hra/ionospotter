/* rp_log.c — see rp_log.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "rp_log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define SEEN 1024               /* the seqs remembered: twice what the agent keeps */

struct _SkimHdRpLog {
  char    *path, *path1;
  char     token[33];
  /* under mu */
  GMutex   mu;
  int      fd;                  /* −1 = none yet                              */
  struct in_addr local;
  guint16  port;
  guint32  run;                 /* the agent's run the seqs belong to (0 = none) */
  guint64  upto;                /* every line up to this one is here (or gone) */
  guint64  seen[SEEN];          /* seen[seq % SEEN] == seq: written           */
  GThread *thread;
  gint     stop;
};

/* Where the last run stopped: the file's last line. */
static void resume(SkimHdRpLog *l) {
  FILE *f = fopen(l->path, "r");
  if (!f) { return; }
  char b[4097];
  if (fseek(f, 0, SEEK_END) == 0) {
    const long size = ftell(f);
    fseek(f, size > 4096 ? size - 4096 : 0, SEEK_SET);
    const size_t n = fread(b, 1, sizeof(b) - 1, f);
    b[n] = 0;
    char **line = g_strsplit(b, "\n", -1);
    for (guint i = 0; line[i]; i++) {
      unsigned run;
      unsigned long long seq;
      if (sscanf(line[i], "%*40s %8x %llu ", &run, &seq) != 2 || !run) { continue; }
      if (run != l->run) { l->run = run; l->upto = 0; }
      if (seq > l->upto) { l->upto = seq; }
    }
    g_strfreev(line);
  }
  fclose(f);
}

SkimHdRpLog *skim_hd_rp_log_new(const char *dir) {
  SkimHdRpLog *l = g_new0(SkimHdRpLog, 1);
  g_mutex_init(&l->mu);
  l->path = g_build_filename(dir, "rp-log.txt", NULL);
  l->path1 = g_build_filename(dir, "rp-log.1.txt", NULL);
  l->fd = -1;
  guint8 r[16];
  const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  const gboolean ok = fd >= 0 && read(fd, r, sizeof r) == (gssize)sizeof r;
  if (fd >= 0) { close(fd); }
  if (ok) {
    for (guint i = 0; i < sizeof r; i++) { g_snprintf(l->token + 2 * i, 3, "%02x", r[i]); }
  }                                               /* else no token: never asks */
  resume(l);
  return l;
}

static void close_socket(SkimHdRpLog *l) {
  if (l->thread) {
    g_atomic_int_set(&l->stop, 1);
    g_thread_join(l->thread);
    l->thread = NULL;
  }
  if (l->fd >= 0) { close(l->fd); }
  l->fd = -1;
}

void skim_hd_rp_log_free(SkimHdRpLog *l) {
  if (!l) { return; }
  close_socket(l);
  g_mutex_clear(&l->mu);
  g_free(l->path);
  g_free(l->path1);
  g_free(l);
}

/* The file's lines of one datagram, in one write. */
static void append(SkimHdRpLog *l, const char *text, gsize len) {
  struct stat st;
  if (stat(l->path, &st) == 0 && st.st_size + (off_t)len > SKIM_HD_RP_LOG_MAX) { g_rename(l->path, l->path1); }
  const int fd = open(l->path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
  if (fd < 0) { return; }
  while (len) {
    const gssize w = write(fd, text, len);
    if (w < 0 && errno == EINTR) { continue; }
    if (w <= 0) { break; }                        /* a full disk: the program's log has them */
    text += w;
    len -= (gsize)w;
  }
  close(fd);
}

gboolean skim_hd_rp_log_take(SkimHdRpLog *l, const char *data, gsize len) {
  const gint64 now = g_get_real_time() / 1000;
  char head[128];
  const char *nl = memchr(data, '\n', len);
  if (!l->token[0] || !nl || (gsize)(nl - data) >= sizeof(head)) { return FALSE; }
  memcpy(head, data, (gsize)(nl - data));
  head[nl - data] = 0;
  char token[33];
  unsigned run;
  long long now_ms;
  unsigned long long oldest;
  if (sscanf(head, "SKRL1 %32s %8x %lld %llu", token, &run, &now_ms, &oldest) != 4 ||
      strcmp(token, l->token) != 0 || !run || !oldest) {
    return FALSE;
  }
  GString *out = g_string_new(NULL);
  g_mutex_lock(&l->mu);
  if (run != l->run) {                            /* the agent started anew */
    l->run = run;
    l->upto = 0;
    memset(l->seen, 0, sizeof(l->seen));
  }
  if (oldest > l->upto + 1) {                     /* no longer kept there: never to come */
    guint64 lost = 0;
    for (guint64 q = MAX(l->upto + 1, oldest > SEEN ? oldest - SEEN : 1); q < oldest; q++) { lost += l->seen[q % SEEN] != q; }
    if (lost) { g_message("redpitaya: %" G_GUINT64_FORMAT " lines of the board's log are gone", lost); }
    l->upto = oldest - 1;
  }
  for (const char *p = nl + 1, *end = data + len; p < end;) {
    const char *e = memchr(p, '\n', (gsize)(end - p));
    if (!e) { break; }
    char line[512];
    const gsize n = MIN((gsize)(e - p), sizeof(line) - 1);
    memcpy(line, p, n);
    line[n] = 0;
    p = e + 1;
    unsigned long long seq;
    long long ms;
    char src[4];
    int at = 0;
    if (sscanf(line, "%llu %lld %3s %n", &seq, &ms, src, &at) != 3 || !at || (src[0] != 'a' && src[0] != 'k')) { continue; }
    if (seq <= l->upto || seq > l->upto + SEEN || l->seen[seq % SEEN] == seq) { continue; }
    l->seen[seq % SEEN] = seq;
    char *text = g_utf8_make_valid(line + at, -1);
    for (char *c = text; *c; c++) { if ((guchar)*c < 0x20 || *c == 0x7f) { *c = ' '; } }
    /* its time: the board's uptime, told against now in the same datagram */
    const gint64 t = now - CLAMP(now_ms - ms, 0, now);
    GDateTime *d = g_date_time_new_from_unix_utc(t / 1000);
    char *ts = g_date_time_format(d, "%Y-%m-%dT%H:%M:%S"), *hms = g_date_time_format(d, "%H:%M:%S");
    char from[16];
    g_snprintf(from, sizeof(from), src[0] == 'a' ? "agent" : "kernel.%c", src[1] ? src[1] : '?');
    g_string_append_printf(out, "%s.%03dZ %08x %llu %s %s\n", ts, (int)(t % 1000), run, seq, from, text);
    if (src[0] == 'a' || (src[1] >= '0' && src[1] <= '3')) {
      g_message("redpitaya: its %s, %sZ: %s", src[0] == 'a' ? "agent" : "kernel", hms, text);
    }
    g_free(hms);
    g_free(ts);
    g_date_time_unref(d);
    g_free(text);
  }
  while (l->seen[(l->upto + 1) % SEEN] == l->upto + 1) { l->upto++; }
  if (out->len) { append(l, out->str, out->len); }
  g_mutex_unlock(&l->mu);
  g_string_free(out, TRUE);
  return TRUE;
}

static gpointer log_thread(gpointer data) {
  SkimHdRpLog *l = data;
  char b[2048];
  while (!g_atomic_int_get(&l->stop)) {
    struct pollfd p = { .fd = l->fd, .events = POLLIN };
    if (poll(&p, 1, 500) <= 0) { continue; }
    const gssize n = recv(l->fd, b, sizeof b, MSG_DONTWAIT);
    if (n > 0) { skim_hd_rp_log_take(l, b, (gsize)n); }
  }
  return NULL;
}

/* This PC's address towards host: what a datagram there would leave from. */
static gboolean local_towards(const char *host, struct in_addr *out) {
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(9) };
  if (inet_pton(AF_INET, host, &a.sin_addr) != 1) { return FALSE; }
  const int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (s < 0) { return FALSE; }
  socklen_t n = sizeof a;
  const gboolean ok = connect(s, (struct sockaddr *)&a, sizeof a) == 0 &&   /* nothing is sent */
                      getsockname(s, (struct sockaddr *)&a, &n) == 0 && a.sin_addr.s_addr != htonl(INADDR_ANY);
  close(s);
  *out = a.sin_addr;
  return ok;
}

char *skim_hd_rp_log_ask(SkimHdRpLog *l, const char *host) {
  struct in_addr here;
  if (!l->token[0] || !host || !local_towards(host, &here)) { return NULL; }
  if (l->fd >= 0 && l->local.s_addr != here.s_addr) { close_socket(l); }
  if (l->fd < 0) {
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr = here };
    socklen_t n = sizeof a;
    const int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) { return NULL; }
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || getsockname(s, (struct sockaddr *)&a, &n) != 0) {
      close(s);
      return NULL;
    }
    l->fd = s;
    l->local = here;
    l->port = ntohs(a.sin_port);
    g_atomic_int_set(&l->stop, 0);
    l->thread = g_thread_new("rp-log", log_thread, l);
  }
  char ip[INET_ADDRSTRLEN];
  inet_ntop(AF_INET, &here, ip, sizeof ip);
  g_mutex_lock(&l->mu);
  char *s = g_strdup_printf("log %s %u %s %08x %" G_GUINT64_FORMAT, ip, l->port, l->token, l->run, l->upto);
  g_mutex_unlock(&l->mu);
  return s;
}
