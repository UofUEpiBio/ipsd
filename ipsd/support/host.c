#define _GNU_SOURCE
#include "support.h"

#include <aux/complain.h>
#include <aux/platform.h>

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(IPSD_PLAT_APPLE)
#include <libproc.h>
#include <mach-o/dyld.h>
#endif /* IPSD_PLAT_APPLE */

#define RESPONSE_FD 3
#define MAX_RESPONSE (64 * 1024 * 1024)
#define STARTUP_TIMEOUT 300

/* How often the limits are checked while a helper is quiet. */
#define SAMPLE_MILLISECONDS 10

static char helper_path[PATH_MAX];
static char cache_path[PATH_MAX];
static char environment_hash[65];
static unsigned int request_timeout;
static uint64_t memory_limit;

static int find_helper(void) {
    char executable[PATH_MAX];

#if defined(IPSD_PLAT_APPLE)
    uint32_t size = sizeof(executable);
    if (_NSGetExecutablePath(executable, &size) != 0) {
        return -1;
    }
#else
    ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    if (length < 0) {
        return -1;
    }

    executable[length] = '\0';
#endif /* IPSD_PLAT_APPLE */

    char resolved[PATH_MAX];
    if (realpath(executable, resolved) == NULL) {
        return -1;
    }

    char *slash = strrchr(resolved, '/');
    if (slash == NULL) {
        return -1;
    }

    *slash = '\0';

    int written = snprintf(helper_path, sizeof(helper_path), "%s/%s", resolved, IPSD_HELPER_NAME);

    return written < (int)sizeof(helper_path) ? 0 : -1;
}

static int make_directory(char path[PATH_MAX]) {
    char template[] = "/tmp/ipsd.XXXXXX";

    if (mkdtemp(template) == NULL) {
        return -1;
    }

    /* The sandbox matches resolved paths only. */
    return realpath(template, path) == NULL ? -1 : 0;
}

static int remove_entry(const char *path, const struct stat *info, int type, struct FTW *ftw) {
    return remove(path);
}

static void remove_directory(const char *path) {
    if (path[0] != '\0') {
        nftw(path, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    }
}

static void exec_helper(char *const argv[], char *const envp[], int input, int output, int timeout) {
    int null = open("/dev/null", O_WRONLY);

    /* Move both out of the way so neither dup2 clobbers the other. */
    input = fcntl(input, F_DUPFD, RESPONSE_FD + 1);
    output = fcntl(output, F_DUPFD, RESPONSE_FD + 1);
    if (null < 0 || input < 0 || output < 0) {
        _exit(127);
    }

    dup2(input, STDIN_FILENO);
    dup2(null, STDOUT_FILENO);
    dup2(output, RESPONSE_FD);

    for (int fd = RESPONSE_FD + 1; fd < getdtablesize(); fd++) {
        close(fd);
    }

    /* Linux sends SIGKILL, not SIGXCPU, on reaching the hard limit. */
    struct rlimit cpu = {.rlim_cur = timeout, .rlim_max = timeout + 1};
    struct rlimit file_size = {.rlim_cur = MAX_RESPONSE, .rlim_max = MAX_RESPONSE};

    setrlimit(RLIMIT_CPU, &cpu);
    setrlimit(RLIMIT_FSIZE, &file_size);

#if !defined(IPSD_PLAT_APPLE)
    /* macOS does not enforce this, so there the daemon watches the helper instead. */
    struct rlimit data = {.rlim_cur = memory_limit, .rlim_max = memory_limit};

    if (setrlimit(RLIMIT_DATA, &data) != 0) {
        _exit(127);
    }
#endif /* IPSD_PLAT_APPLE */

    /* The daemon blocks some signals, and the mask would survive the exec. */
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);

    execve(helper_path, argv, envp);
    _exit(127);
}

static double now(void) {
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);

    return time.tv_sec + time.tv_nsec / 1e9;
}

static bool over_memory(pid_t pid) {
#if defined(IPSD_PLAT_APPLE)
    struct rusage_info_v4 usage;

    if (proc_pid_rusage(pid, RUSAGE_INFO_V4, (rusage_info_t *)&usage) != 0) {
        return false;
    }

    /* The peak, so that a spike between two samples still counts. */
    return usage.ri_lifetime_max_phys_footprint > memory_limit;
#else
    return false;
#endif /* IPSD_PLAT_APPLE */
}

static int check_limits(pid_t pid, double deadline) {
    if (over_memory(pid)) {
        return 507;
    }

    return now() < deadline ? 200 : 504;
}

/* Returns an HTTP status code. */
static int collect(int fd, pid_t pid, double deadline, struct IPSD_SupportResult *result) {
    size_t capacity = 0;

    for (;;) {
        int status = check_limits(pid, deadline);
        if (status != 200) {
            return status;
        }

        struct pollfd poll_fd = {.fd = fd, .events = POLLIN};
        int ready = poll(&poll_fd, 1, SAMPLE_MILLISECONDS);
        if (ready < 0 && errno != EINTR) {
            return 500;
        }

        if (ready <= 0) {
            continue;
        }

        if (result->length == capacity) {
            if (capacity >= MAX_RESPONSE) {
                return 413;
            }

            capacity = capacity == 0 ? 65536 : capacity * 2;
            char *body = realloc(result->body, capacity);
            if (body == NULL) {
                return 500;
            }

            result->body = body;
        }

        ssize_t count = read(fd, result->body + result->length, capacity - result->length);
        if (count < 0 && errno != EINTR) {
            return 500;
        }

        if (count == 0) {
            return 200;
        }

        if (count > 0) {
            result->length += count;
        }
    }
}

static void discard(pid_t pid) {
    kill(pid, SIGKILL);

    while (waitpid(pid, NULL, 0) == -1 && errno == EINTR) {
    }
}

static int reap(pid_t pid, double deadline, int *wait_status) {
    const struct timespec pause = {.tv_nsec = SAMPLE_MILLISECONDS * 1000 * 1000};

    for (;;) {
        pid_t reaped = waitpid(pid, wait_status, WNOHANG);
        if (reaped == pid) {
            return 200;
        }

        if (reaped == -1 && errno != EINTR) {
            return 500;
        }

        int status = check_limits(pid, deadline);
        if (status != 200) {
            discard(pid);

            return status;
        }

        nanosleep(&pause, NULL);
    }
}

static void run_helper(
  char *const argv[],
  char *const envp[],
  int input,
  int timeout,
  struct IPSD_SupportResult *result
) {
    *result = (struct IPSD_SupportResult) {.status = 500};

    int pipefd[2];
    if (pipe(pipefd) == -1) {
        ipsd_error("failed to open pipe: %s", strerror(errno));

        return;
    }

    pid_t pid = fork();
    if (pid == -1) {
        ipsd_error("failed to fork: %s", strerror(errno));
        close(pipefd[0]);
        close(pipefd[1]);

        return;
    }

    if (pid == 0) {
        exec_helper(argv, envp, input, pipefd[1], timeout);
    }

    close(pipefd[1]);

    const double deadline = now() + timeout;
    result->status = collect(pipefd[0], pid, deadline, result);
    close(pipefd[0]);

    if (result->status != 200) {
        discard(pid);

        return;
    }

    int wait_status;
    result->status = reap(pid, deadline, &wait_status);

    if (result->status == 200 && (!WIFEXITED(wait_status) || WEXITSTATUS(wait_status) != 0)) {
        result->status = WIFSIGNALED(wait_status) && WTERMSIG(wait_status) == SIGXCPU ? 504 : 500;
    }

    if (result->status == 200 && result->length == 0) {
        result->status = 500;
    }
}

int ipsd_support_start(unsigned int timeout, uint64_t memory) {
    request_timeout = timeout;
    memory_limit = memory;

    if (find_helper() != 0 || make_directory(cache_path) != 0) {
        ipsd_error("failed to prepare the interpreter helper: %s", strerror(errno));

        return -1;
    }

    char cache[PATH_MAX + 32];
    snprintf(cache, sizeof(cache), "IPSD_CACHE=%s", cache_path);

    char *const argv[] = {IPSD_HELPER_NAME, "--check", NULL};
    char *const envp[] = {cache, "LANG=en_US.UTF-8", NULL};

    int null = open("/dev/null", O_RDONLY);
    struct IPSD_SupportResult result;

    run_helper(argv, envp, null, STARTUP_TIMEOUT, &result);
    close(null);

    bool ok = result.status == 200 && result.length > 0 && result.length < sizeof(environment_hash);
    if (ok) {
        memcpy(environment_hash, result.body, result.length);
    }

    free(result.body);

    return ok ? 0 : -1;
}

void ipsd_support_stop(void) {
    remove_directory(cache_path);
}

void ipsd_support_run(const char *request, size_t request_length, struct IPSD_SupportResult *result) {
    *result = (struct IPSD_SupportResult) {.status = 500};

    char scratch[PATH_MAX] = "";
    FILE *input = tmpfile();
    if (
      input == NULL || fwrite(request, 1, request_length, input) != request_length
      || fflush(input) != 0 || fseek(input, 0, SEEK_SET) != 0 || make_directory(scratch) != 0
    ) {
        ipsd_error("failed to stage a request: %s", strerror(errno));
        goto done;
    }

    char home[PATH_MAX + 32];
    char temporary[PATH_MAX + 32];
    char cache[PATH_MAX + 32];
    char hash[sizeof(environment_hash) + 32];

    snprintf(home, sizeof(home), "HOME=%s", scratch);
    snprintf(temporary, sizeof(temporary), "TMPDIR=%s", scratch);
    snprintf(cache, sizeof(cache), "IPSD_CACHE=%s", cache_path);
    snprintf(hash, sizeof(hash), "IPSD_ENVIRONMENT=%s", environment_hash);

    char *const argv[] = {IPSD_HELPER_NAME, NULL};
    char *const envp[] = {home, temporary, cache, hash, "LANG=en_US.UTF-8", NULL};

    run_helper(argv, envp, fileno(input), request_timeout, result);

done:
    if (input != NULL) {
        fclose(input);
    }

    remove_directory(scratch);
}
