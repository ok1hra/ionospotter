/* sandbox.c — see sandbox.h. Part of IonoSpotter. GPL-3.0-or-later.
 * Copyright (C) 2026 Dan Pech OK1HRA. */
#include "sandbox.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#if __has_include(<linux/landlock.h>)
#include <linux/landlock.h>
#define HAVE_LANDLOCK 1
#endif

#if __has_include(<linux/audit.h>)
#include <linux/audit.h>
#endif

/* ---- limits ------------------------------------------------------------------------ */

static int limits(size_t mem_mb) {
  int ok = prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0;
  ok &= prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) == 0;
  struct rlimit r0 = { 0, 0 };
  ok &= setrlimit(RLIMIT_CORE, &r0) == 0;
  ok &= setrlimit(RLIMIT_NPROC, &r0) == 0;
  struct rlimit rf = { 64, 64 };
  ok &= setrlimit(RLIMIT_NOFILE, &rf) == 0;
  if (mem_mb) {
    struct rlimit rm = { (rlim_t)mem_mb << 20, (rlim_t)mem_mb << 20 };
    ok &= setrlimit(RLIMIT_AS, &rm) == 0;
  }
  return ok ? 1 : -1;
}

/* ---- Landlock ---------------------------------------------------------------------- */

#ifdef HAVE_LANDLOCK
static int ll_add(int rs, const char *path, uint64_t allowed) {
  const int fd = open(path, O_PATH | O_CLOEXEC);
  if (fd < 0) { return -1; }
  struct landlock_path_beneath_attr pb = { .allowed_access = allowed, .parent_fd = fd };
  const int r = (int)syscall(SYS_landlock_add_rule, rs, LANDLOCK_RULE_PATH_BENEATH, &pb, 0);
  close(fd);
  return r;
}
#endif

static int landlock(const char *const *rd, const char *const *wr, int *abi_out) {
#ifdef HAVE_LANDLOCK
  const int abi = (int)syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
  *abi_out = abi > 0 ? abi : 0;
  if (abi <= 0) { return 0; }                    /* no Landlock in this kernel */
  uint64_t all = LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE |
                 LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR |
                 LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE |
                 LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR |
                 LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK |
                 LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK |
                 LANDLOCK_ACCESS_FS_MAKE_SYM;
  uint64_t trunc = 0;
#ifdef LANDLOCK_ACCESS_FS_REFER
  if (abi >= 2) { all |= LANDLOCK_ACCESS_FS_REFER; }
#endif
#ifdef LANDLOCK_ACCESS_FS_TRUNCATE
  if (abi >= 3) { all |= LANDLOCK_ACCESS_FS_TRUNCATE; trunc = LANDLOCK_ACCESS_FS_TRUNCATE; }
#endif
#ifdef LANDLOCK_ACCESS_FS_IOCTL_DEV
  if (abi >= 5) { all |= LANDLOCK_ACCESS_FS_IOCTL_DEV; }
#endif
  struct landlock_ruleset_attr ra = { .handled_access_fs = all };
  const int rs = (int)syscall(SYS_landlock_create_ruleset, &ra, sizeof(ra), 0);
  if (rs < 0) { return -1; }
  int ok = 1;
  for (const char *const *p = rd; p && *p; p++) {
    /* a directory: its files and its listing; a file: itself */
    ok &= ll_add(rs, *p, LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR) == 0 ||
          ll_add(rs, *p, LANDLOCK_ACCESS_FS_READ_FILE) == 0;
  }
  for (const char *const *p = wr; p && *p; p++) {
    ok &= ll_add(rs, *p, LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE | trunc) == 0;
  }
  ok &= syscall(SYS_landlock_restrict_self, rs, 0) == 0;
  close(rs);
  return ok ? 1 : -1;
#else
  (void)rd; (void)wr;
  *abi_out = 0;
  return 0;
#endif
}

/* ---- seccomp ----------------------------------------------------------------------- */

#if defined(__x86_64__)
#define SB_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define SB_ARCH AUDIT_ARCH_AARCH64
#elif defined(__arm__)
#define SB_ARCH AUDIT_ARCH_ARM
#endif

#ifdef SB_ARCH
static const long ALLOW[] = {
  SYS_read, SYS_write, SYS_pread64, SYS_pwrite64, SYS_lseek, SYS_close,
#ifdef SYS_fstat
  SYS_fstat,
#endif
#ifdef SYS_mmap
  SYS_mmap,
#endif
#ifdef SYS_newfstatat
  SYS_newfstatat,
#endif
  SYS_munmap, SYS_mremap, SYS_mprotect, SYS_madvise, SYS_brk,
  SYS_futex, SYS_fcntl, SYS_exit, SYS_exit_group, SYS_rt_sigreturn, SYS_rt_sigprocmask,
  SYS_getpid, SYS_gettid, SYS_clock_gettime, SYS_gettimeofday, SYS_nanosleep,
  SYS_clock_nanosleep, SYS_sched_yield, SYS_openat, SYS_getrandom, SYS_ftruncate,
  SYS_fsync, SYS_fdatasync, SYS_getcwd, SYS_ppoll, SYS_readlinkat,
  SYS_statx, SYS_faccessat, SYS_uname, SYS_getuid, SYS_geteuid,
#ifdef SYS_open
  SYS_open,
#endif
#ifdef SYS_stat
  SYS_stat, SYS_lstat,
#endif
#ifdef SYS_poll
  SYS_poll,
#endif
#ifdef SYS_access
  SYS_access,
#endif
#ifdef SYS_readlink
  SYS_readlink,
#endif
#ifdef SYS_faccessat2
  SYS_faccessat2,
#endif
#ifdef SYS_fcntl64
  SYS_fcntl64, SYS_fstat64, SYS_mmap2, SYS_ftruncate64, SYS_fstatat64, SYS_stat64, SYS_lstat64,
  SYS_llseek, SYS_clock_gettime64, SYS_clock_nanosleep_time64, SYS_futex_time64,
#endif
#ifdef SYS_rseq
  SYS_rseq,
#endif
};

static const long KILL[] = {
  SYS_execve, SYS_execveat, SYS_socket, SYS_socketpair, SYS_connect, SYS_bind, SYS_listen,
  SYS_accept4, SYS_sendto, SYS_sendmsg, SYS_ptrace, SYS_clone, SYS_process_vm_readv,
  SYS_process_vm_writev, SYS_kill, SYS_tgkill, SYS_setuid, SYS_setgid, SYS_mount,
  SYS_unlinkat, SYS_renameat, SYS_symlinkat, SYS_linkat, SYS_fchmodat, SYS_fchownat,
#ifdef SYS_clone3
  SYS_clone3,
#endif
#ifdef SYS_fork
  SYS_fork, SYS_vfork,
#endif
#ifdef SYS_accept
  SYS_accept,
#endif
#ifdef SYS_unlink
  SYS_unlink, SYS_rename, SYS_chmod, SYS_chown,
#endif
};
#endif

static int seccomp_on(void) {
#ifdef SB_ARCH
  enum { N_A = sizeof(ALLOW) / sizeof(ALLOW[0]), N_K = sizeof(KILL) / sizeof(KILL[0]) };
  struct sock_filter f[4 + 2 * (N_A + N_K) + 1];
  size_t n = 0;
  f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
  f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SB_ARCH, 1, 0);
  f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
  f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
  for (size_t i = 0; i < N_K; i++) {
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)KILL[i], 0, 1);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
  }
  for (size_t i = 0; i < N_A; i++) {
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)ALLOW[i], 0, 1);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
  }
  f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA));
  struct sock_fprog prog = { .len = (unsigned short)n, .filter = f };
  return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0) == 0 ? 1 : -1;
#else
  return 0;
#endif
}

int skim_sandbox_enter(const char *const *read, const char *const *write, size_t mem_mb,
                       SkimSandboxResult *res) {
  SkimSandboxResult r = { 0, 0, 0, 0 };
  r.limits = limits(mem_mb);
  r.landlock = landlock(read, write, &r.landlock_abi);
  r.seccomp = r.limits > 0 ? seccomp_on() : -1;      /* needs no_new_privs */
  if (res) { *res = r; }
  return (r.limits < 0 || r.landlock < 0 || r.seccomp < 0) ? -1 : 0;
}
