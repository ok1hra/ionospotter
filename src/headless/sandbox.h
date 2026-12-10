/* sandbox.h — the spot database's query helper shuts itself in (docs/SPOTDB.md,
 * docs/WEB-SECURITY.md "The database").
 *
 * Called once, after the helper opened its database files and before it
 * reads its first request:
 *
 *   - no new privileges (PR_SET_NO_NEW_PRIVS), no core dumps, a memory cap,
 *     no more processes, few file descriptors;
 *   - Landlock (Linux ≥ 5.13): the file system shrinks to reading the paths
 *     in `read` and reading and writing those in `write` (SQLite's -shm
 *     files: a WAL reader keeps its index there) — nothing else is there,
 *     not the config, not the state, not the home;
 *   - seccomp: a short list of system calls SQLite needs; any other fails
 *     with EPERM, and those that would reach out — execve, socket, connect,
 *     fork/clone, ptrace, process_vm_* — kill the process.
 *
 * Plain C (no GLib: nothing that loads files lazily after the walls are
 * up). x86_64, aarch64 and armhf have the seccomp list; elsewhere seccomp
 * is skipped and said so.
 *
 * Copyright (C) 2026 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later.
 */
#pragma once

#include <stddef.h>

/* What came up: each part 1 = in place, 0 = not available here (the
 * kernel's or the architecture's), -1 = failed. */
typedef struct {
  int limits, landlock, seccomp;
  int landlock_abi;
} SkimSandboxResult;

/* read / write: NULL-terminated path lists (may be NULL). mem_mb: the
 * address space cap. Returns 0 when nothing failed (a part not available
 * is no failure), else -1; *res says what is in place. */
int skim_sandbox_enter(const char *const *read, const char *const *write, size_t mem_mb,
                       SkimSandboxResult *res);
