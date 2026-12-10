/* spotpack.h — a day of spots packed into a block (docs/SPOTDB.md "Packed
 * days"): the spot database keeps the days older than [db] pack_after_days
 * as one block a UTC day × band × mode instead of rows.
 *
 * A block is columnar: the rows sorted by (t, id), each column after the
 * other — id and t as deltas, the rest as varints (signed ones zig-zagged,
 * a nullable one +1 with 0 for NULL), the message length-prefixed — and the
 * whole of it through zlib (level 9). Band and mode are the block's, not a
 * row's. What one row holds is SkimPackRow: the spots table's columns.
 *
 *   "SKP1" · varint n · ids · ts · call_ids · freqs · src_ids · flags ·
 *   snr · speed · phase_db · phase_a_db · ab_db · share_a · msgs   (zlib'd
 *   after the magic and n's varint: the magic stays readable)
 *
 * Plain C and zlib — the writer (spotdb.c) packs, the sandboxed query
 * helper (dbq_main.c) and --db-export unpack.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define SKIM_PACK_NULL INT32_MIN   /* a nullable column's NULL               */
#define SKIM_PACK_MSG  64          /* a message's bytes, at most (with its 0) */

typedef struct {
  int64_t id, t, call_id, freq, src_id;
  int32_t flags;
  int32_t snr, speed, phase_db, phase_a_db, ab_db, share_a;   /* SKIM_PACK_NULL = NULL */
  char    msg[SKIM_PACK_MSG];                                   /* "" = NULL             */
} SkimPackRow;

/* Pack n rows (sorted by t, id — the caller's order is kept). Returns a
 * malloc'd block and its size in *len, NULL on failure. *raw: the columns'
 * bytes before zlib (the compression's ratio). */
unsigned char *skim_pack(const SkimPackRow *rows, size_t n, size_t *len, size_t *raw);

/* Unpack a block: a malloc'd array of rows (*n of them), NULL when it is
 * not a block or is damaged. max_rows: a block claiming more is refused. */
SkimPackRow *skim_unpack(const unsigned char *block, size_t len, size_t max_rows, size_t *n);
