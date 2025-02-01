#define _GNU_SOURCE
#include "seatbelt.h"
#include <aux/complain.h>

void ipsd_seatbelt_issue_relavent_warnings() {
#if defined(IPSD_SEATBELT_IS_PEDAL_TO_THE_METAL)
    ipsd_warning("Seatbelt doesn't exist, malicious code execution is easy.");
#elif defined(IPSD_SEATBELT_IS_WEAK)
    ipsd_warning(
      "seatbelt is using method '%s', malicious code execution is easy.", IPSD_SEATBELT_METHOD_HUMAN
    );
#else
    ipsd_info("using a strong seatbelt (method '%s').", IPSD_SEATBELT_METHOD_HUMAN);
    ipsd_info("malicious code execution is now considered a bug.");
#endif
}

#if defined(IPSD_SEATBELT_USE_NONE)
int ipsd_seatbelt_buckle_up(
  const char *venv,
  const char *prefix,
  const char *scratch,
  const char *cache
) {
    return 0;
}
#elif defined(IPSD_SEATBELT_USE_SANDBOX_INIT)
#include <sandbox.h>
#include <stdio.h>
#include <string.h>

#define RESTRICT_SANDBOX_PROFILE                                                                   \
    "(version 1)\n"                                                                                \
    "(deny default)\n"                                                                             \
    "(allow sysctl-read)\n"                                                                        \
    "(allow file-read-metadata)\n"                                                                 \
    "(allow file-read*\n"                                                                          \
    "  (literal \"/\") (literal \"/dev/null\") (literal \"/dev/urandom\")\n"                       \
    "  (subpath \"/usr/lib\") (subpath \"/usr/share\") (subpath \"/System\")\n"                    \
    "  (subpath \"/Library/Fonts\") (subpath \"/opt/homebrew/opt\")\n"                             \
    "  (subpath \"/opt/homebrew/Cellar\") (subpath \"/opt/homebrew/lib\"))\n"                      \
    "(deny file-read* (subpath \"/System/Volumes\"))\n"                                            \
    "(allow file-read* (subpath \"%s\") (subpath \"%s\") (subpath \"%s\"))\n"                      \
    "(allow file-write* (literal \"/dev/null\"))\n"                                                \
    "(allow file-read* file-write* (subpath \"%s\"))\n"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
int ipsd_seatbelt_buckle_up(
  const char *venv,
  const char *prefix,
  const char *scratch,
  const char *cache
) {
    const char *paths[] = {venv, prefix, cache, scratch};

    for (size_t i = 0; i < sizeof(paths) / sizeof(*paths); i++) {
        if (strpbrk(paths[i], "\"\\") != NULL) {
            ipsd_error("unsupported character in path: %s", paths[i]);

            return 1;
        }
    }

    char profile[8192];
    int length
      = snprintf(profile, sizeof(profile), RESTRICT_SANDBOX_PROFILE, venv, prefix, cache, scratch);
    if (length >= (int)sizeof(profile)) {
        ipsd_error("sandbox profile is too long");

        return 1;
    }

    char *error;
    if (sandbox_init(profile, 0, &error) != 0) {
        ipsd_error("sandbox (seatbelt) initiation failed: %s", error);
        sandbox_free_error(error);

        return 1;
    }

    return 0;
}
#pragma clang diagnostic pop
#elif defined(IPSD_SEATBELT_USE_SECCOMP)
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#if defined(__x86_64__)
#define SECCOMP_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define SECCOMP_ARCH AUDIT_ARCH_AARCH64
#else
#error seccomp(2) support is limited to x86-64 and AArch64.
#endif

#ifndef LANDLOCK_ACCESS_FS_REFER
#define LANDLOCK_ACCESS_FS_REFER (1ULL << 13)
#endif

#ifndef LANDLOCK_ACCESS_FS_TRUNCATE
#define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 14)
#endif

#ifndef PR_SET_VMA
#define PR_SET_VMA 0x53564d41
#endif

/* Truncation can only be restricted from this version on. */
#define LANDLOCK_MINIMUM_ABI 3

#define ACCESS_ALL ((LANDLOCK_ACCESS_FS_TRUNCATE << 1) - 1)
#define ACCESS_READ (LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR)
#define ACCESS_WRITE                                                                               \
    (ACCESS_READ | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_TRUNCATE                     \
     | LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE                              \
     | LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SYM     \
     | LANDLOCK_ACCESS_FS_REFER)
#define ACCESS_FILE                                                                                \
    (LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_READ_FILE     \
     | LANDLOCK_ACCESS_FS_TRUNCATE)

static int allow_path(int ruleset, const char *path, uint64_t access, int required) {
    int fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0) {
        if (!required && errno == ENOENT) {
            return 0;
        }

        ipsd_error("landlock: cannot open %s: %s", path, strerror(errno));

        return 1;
    }

    struct stat info;
    if (fstat(fd, &info) == 0 && !S_ISDIR(info.st_mode)) {
        access &= ACCESS_FILE;
    }

    struct landlock_path_beneath_attr rule = {.allowed_access = access, .parent_fd = fd};
    long result = syscall(__NR_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule, 0);
    if (result != 0) {
        ipsd_error("landlock: cannot allow %s: %s", path, strerror(errno));
    }

    close(fd);

    return result != 0;
}

static int
restrict_filesystem(const char *venv, const char *prefix, const char *scratch, const char *cache) {
    long abi = syscall(__NR_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if (abi < LANDLOCK_MINIMUM_ABI) {
        ipsd_error("landlock ABI %d or newer is required (Linux 6.2)", LANDLOCK_MINIMUM_ABI);

        return 1;
    }

    struct landlock_ruleset_attr attributes = {.handled_access_fs = ACCESS_ALL};
    int ruleset = syscall(__NR_landlock_create_ruleset, &attributes, sizeof(attributes), 0);
    if (ruleset < 0) {
        ipsd_error("landlock: cannot create a ruleset: %s", strerror(errno));

        return 1;
    }

    static const char *system_paths[] = {
      "/usr",
      "/lib",
      "/lib64",
      "/etc/ld.so.cache",
      "/etc/localtime",
      "/etc/fonts",
      "/etc/R",
      "/var/cache/fontconfig",
      "/proc/self",
      "/proc/cpuinfo",
      "/proc/meminfo",
      "/proc/stat",
      "/sys/devices/system/cpu",
      "/dev/urandom",
    };

    int failed = 0;
    for (size_t i = 0; i < sizeof(system_paths) / sizeof(*system_paths); i++) {
        failed |= allow_path(ruleset, system_paths[i], ACCESS_READ, 0);
    }

    failed |= allow_path(ruleset, "/dev/null", ACCESS_WRITE, 1);
    failed |= allow_path(ruleset, venv, ACCESS_READ, 1);
    failed |= allow_path(ruleset, prefix, ACCESS_READ, 1);
    failed |= allow_path(ruleset, cache, ACCESS_READ, 1);
    failed |= allow_path(ruleset, scratch, ACCESS_WRITE, 1);

    if (!failed && syscall(__NR_landlock_restrict_self, ruleset, 0) != 0) {
        ipsd_error("landlock: cannot restrict the process: %s", strerror(errno));
        failed = 1;
    }

    close(ruleset);

    return failed;
}

static const int allowed_syscalls[] = {
  /* Files. */
  __NR_read,
  __NR_write,
  __NR_readv,
  __NR_writev,
  __NR_pread64,
  __NR_pwrite64,
  __NR_openat,
  __NR_close,
  __NR_close_range,
  __NR_lseek,
  __NR_fstat,
  __NR_newfstatat,
  __NR_statx,
  __NR_statfs,
  __NR_fstatfs,
  __NR_faccessat,
  __NR_faccessat2,
  __NR_readlinkat,
  __NR_getdents64,
  __NR_getcwd,
  __NR_chdir,
  __NR_fchdir,
  __NR_mkdirat,
  __NR_unlinkat,
  __NR_renameat,
  __NR_renameat2,
  __NR_dup,
  __NR_dup3,
  __NR_fcntl,
  __NR_flock,
  __NR_fsync,
  __NR_fdatasync,
  __NR_ftruncate,
  __NR_pipe2,
  __NR_umask,
#if defined(__x86_64__)
  __NR_open,
  __NR_stat,
  __NR_lstat,
  __NR_access,
  __NR_readlink,
  __NR_getdents,
  __NR_mkdir,
  __NR_rmdir,
  __NR_unlink,
  __NR_rename,
  __NR_dup2,
  __NR_pipe,
  __NR_poll,
  __NR_select,
  __NR_epoll_create,
  __NR_epoll_wait,
  __NR_arch_prctl,
  __NR_time,
#endif
  /* Memory. */
  __NR_brk,
  __NR_mmap,
  __NR_munmap,
  __NR_mprotect,
  __NR_mremap,
  __NR_madvise,
  __NR_membarrier,
  /* Threads and signals. */
  __NR_futex,
  __NR_set_robust_list,
  __NR_set_tid_address,
  __NR_rseq,
  __NR_gettid,
  __NR_sched_yield,
  __NR_sched_getaffinity,
  __NR_getcpu,
  __NR_rt_sigaction,
  __NR_rt_sigprocmask,
  __NR_rt_sigreturn,
  __NR_sigaltstack,
  __NR_restart_syscall,
  __NR_exit,
  __NR_exit_group,
  /* Events and sockets made by socketpair(2). */
  __NR_ppoll,
  __NR_pselect6,
  __NR_epoll_create1,
  __NR_epoll_ctl,
  __NR_epoll_pwait,
  __NR_eventfd2,
  __NR_sendto,
  __NR_recvfrom,
  __NR_sendmsg,
  __NR_recvmsg,
  __NR_shutdown,
  __NR_getsockname,
  __NR_getsockopt,
  __NR_sendfile,
  /* Information. */
  __NR_getpid,
  __NR_getppid,
  __NR_getuid,
  __NR_geteuid,
  __NR_getgid,
  __NR_getegid,
  __NR_uname,
  __NR_sysinfo,
  __NR_getrusage,
  __NR_times,
  __NR_gettimeofday,
  __NR_clock_gettime,
  __NR_clock_getres,
  __NR_clock_nanosleep,
  __NR_nanosleep,
  __NR_getrandom,
};

struct Filter {
    struct sock_filter instructions[512];
    unsigned short length;
};

static void emit(struct Filter *filter, struct sock_filter instruction) {
    filter->instructions[filter->length++] = instruction;
}

static void load(struct Filter *filter, uint32_t offset) {
    emit(filter, (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offset));
}

static void finish(struct Filter *filter, uint32_t action) {
    emit(filter, (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, action));
}

/* Skips `count` instructions unless the loaded value matches. */
static void only_if(struct Filter *filter, uint32_t value, uint8_t count) {
    emit(filter, (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, value, 0, count));
}

static void allow_when_argument_is(
  struct Filter *filter,
  int number,
  int argument,
  const uint32_t *values,
  size_t count
) {
    load(filter, offsetof(struct seccomp_data, nr));
    only_if(filter, number, 2 * count + 2);
    load(filter, offsetof(struct seccomp_data, args[argument]));

    for (size_t i = 0; i < count; i++) {
        only_if(filter, values[i], 1);
        finish(filter, SECCOMP_RET_ALLOW);
    }

    finish(filter, SECCOMP_RET_ERRNO | EPERM);
}

static int restrict_syscalls(void) {
    struct Filter filter = {0};

    load(&filter, offsetof(struct seccomp_data, arch));
    emit(&filter, (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SECCOMP_ARCH, 1, 0));
    finish(&filter, SECCOMP_RET_KILL_PROCESS);
    load(&filter, offsetof(struct seccomp_data, nr));

#if defined(__x86_64__)
    /* The x32 ABI would slip past the numbers below. */
    emit(&filter, (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1));
    finish(&filter, SECCOMP_RET_KILL_PROCESS);
#endif

    for (size_t i = 0; i < sizeof(allowed_syscalls) / sizeof(*allowed_syscalls); i++) {
        only_if(&filter, allowed_syscalls[i], 1);
        finish(&filter, SECCOMP_RET_ALLOW);
    }

    /* glibc falls back to clone(2), whose flags can be inspected. */
    only_if(&filter, __NR_clone3, 1);
    finish(&filter, SECCOMP_RET_ERRNO | ENOSYS);

    only_if(&filter, __NR_clone, 4);
    load(&filter, offsetof(struct seccomp_data, args[0]));
    emit(&filter, (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_THREAD, 0, 1));
    finish(&filter, SECCOMP_RET_ALLOW);
    finish(&filter, SECCOMP_RET_ERRNO | EPERM);

    load(&filter, offsetof(struct seccomp_data, nr));
    only_if(&filter, __NR_socketpair, 7);
    load(&filter, offsetof(struct seccomp_data, args[0]));
    only_if(&filter, AF_UNIX, 4);
    load(&filter, offsetof(struct seccomp_data, args[1]));
    emit(&filter, (struct sock_filter)BPF_STMT(BPF_ALU | BPF_AND | BPF_K, 0xf));
    only_if(&filter, SOCK_STREAM, 1);
    finish(&filter, SECCOMP_RET_ALLOW);
    finish(&filter, SECCOMP_RET_ERRNO | EPERM);

    const uint32_t self[] = {(uint32_t)getpid()};
    const uint32_t current[] = {0};
    const uint32_t requests[] = {FIOCLEX, FIONCLEX, FIONBIO, FIONREAD, TCGETS, TIOCGWINSZ};
    const uint32_t options[] = {PR_SET_NAME, PR_GET_NAME, PR_SET_VMA};
    allow_when_argument_is(&filter, __NR_kill, 0, self, 1);
    allow_when_argument_is(&filter, __NR_tgkill, 0, self, 1);
    allow_when_argument_is(&filter, __NR_prlimit64, 0, current, 1);
    allow_when_argument_is(&filter, __NR_ioctl, 1, requests, sizeof(requests) / sizeof(*requests));
    allow_when_argument_is(&filter, __NR_prctl, 0, options, sizeof(options) / sizeof(*options));

    finish(&filter, SECCOMP_RET_ERRNO | EPERM);

    struct sock_fprog program = {.len = filter.length, .filter = filter.instructions};
    long installed
      = syscall(__NR_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &program);
    if (installed != 0) {
        ipsd_error("seccomp: cannot install the filter: %s", strerror(errno));

        return 1;
    }

    return 0;
}

int ipsd_seatbelt_buckle_up(
  const char *venv,
  const char *prefix,
  const char *scratch,
  const char *cache
) {
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        ipsd_error("cannot set no_new_privs: %s", strerror(errno));

        return 1;
    }

    if (restrict_filesystem(venv, prefix, scratch, cache) != 0) {
        return 1;
    }

    return restrict_syscalls();
}
#elif defined(IPSD_SEATBELT_USE_PLEDGE)
#include <errno.h>
#include <string.h>
#include <unistd.h>

static int reveal(const char *path, const char *permissions, int required) {
    if (unveil(path, permissions) != 0 && (required || errno != ENOENT)) {
        ipsd_error("unveil %s: %s", path, strerror(errno));

        return 1;
    }

    return 0;
}

int ipsd_seatbelt_buckle_up(
  const char *venv,
  const char *prefix,
  const char *scratch,
  const char *cache
) {
    static const char *system_paths[] = {
      "/usr/lib",
      "/usr/libexec/ld.so",
      "/usr/local/lib",
      "/usr/local/share",
      "/usr/share",
      "/usr/X11R6/lib",
      "/var/run/ld.so.hints",
      "/etc/localtime",
      "/dev/urandom",
    };

    int failed = 0;
    for (size_t i = 0; i < sizeof(system_paths) / sizeof(*system_paths); i++) {
        failed |= reveal(system_paths[i], "r", 0);
    }

    failed |= reveal("/dev/null", "rw", 1);
    failed |= reveal(venv, "r", 1);
    failed |= reveal(prefix, "r", 1);
    failed |= reveal(cache, "r", 1);
    failed |= reveal(scratch, "rwc", 1);
    if (failed) {
        return 1;
    }

    /* "error" makes violations fail with ENOSYS instead of killing the interpreter. */
    if (unveil(NULL, NULL) != 0 || pledge("stdio rpath wpath cpath prot_exec error", "") != 0) {
        ipsd_error("pledge: %s", strerror(errno));

        return 1;
    }

    return 0;
}
#endif
