#include "../seatbelt.h"

#if defined(IPSD_SEATBELT_USE_SANDBOX_INIT)
#include <aux/complain.h>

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

#endif /* IPSD_SEATBELT_USE_SANDBOX_INIT */
