#include "../seatbelt.h"

#if defined(IPSD_SEATBELT_USE_PLEDGE)
#include <aux/complain.h>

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

#endif /* IPSD_SEATBELT_USE_PLEDGE */
