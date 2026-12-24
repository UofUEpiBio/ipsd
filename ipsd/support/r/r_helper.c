#define R_NO_REMAP
#define STRICT_R_HEADERS
#include <Rinternals.h>
#include <Rembedded.h>
#include <Rinterface.h>
#include <R_ext/Parse.h>

#include "r_config.h"
#include "../../seatbelt/seatbelt.h"

#include <aux/entry.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RESPONSE_FD 3

/* Keeps the runner out of reach of user code in the global environment. */
#define BOOTSTRAP                                                                                  \
    "function(source, ...) {\n"                                                                    \
    "    runner <- new.env(parent = baseenv())\n"                                                  \
    "    eval(parse(text = source, keep.source = FALSE), runner)\n"                                \
    "    runner$main(...)\n"                                                                       \
    "}\n"

static int initialize(void) {
    if (setenv("R_HOME", IPSD_R_HOME, 1) != 0 || setenv("PATH", "/usr/bin:/bin", 1) != 0) {
        return -1;
    }

    char *arguments[] = {"ipsd-r", "--vanilla", "--silent", "--no-echo"};
    R_SignalHandlers = 0;
    Rf_initEmbeddedR(sizeof(arguments) / sizeof(*arguments), arguments);
    R_Interactive = FALSE;

    return 0;
}

static int send(SEXP response) {
    const unsigned char *data = RAW(response);
    size_t remaining = XLENGTH(response);

    while (remaining > 0) {
        ssize_t count = write(RESPONSE_FD, data, remaining);
        if (count <= 0) {
            return -1;
        }

        data += count;
        remaining -= count;
    }

    return 0;
}

static int run(bool check) {
    ParseStatus status;
    SEXP text = PROTECT(Rf_mkString(BOOTSTRAP));
    SEXP parsed = PROTECT(R_ParseVector(text, -1, &status, R_NilValue));
    if (status != PARSE_OK) {
        UNPROTECT(2);

        return -1;
    }

    int failed = 0;
    SEXP bootstrap = PROTECT(R_tryEval(VECTOR_ELT(parsed, 0), R_GlobalEnv, &failed));
    if (failed) {
        UNPROTECT(3);

        return -1;
    }

    SEXP source = PROTECT(Rf_mkString((const char *)ipsd_runner_source));
    SEXP checking = PROTECT(Rf_ScalarLogical(check));
    SEXP built = PROTECT(Rf_mkString(IPSD_R_FINGERPRINT));
    SEXP version = PROTECT(Rf_mkString(IPSD_R_VERSION));
    SEXP library = PROTECT(Rf_mkString(IPSD_R_LIBRARY));

    SEXP call = PROTECT(Rf_lang6(bootstrap, source, checking, built, version, library));
    SEXP response = PROTECT(R_tryEval(call, R_GlobalEnv, &failed));
    int result = !failed && TYPEOF(response) == RAWSXP ? send(response) : -1;

    UNPROTECT(10);

    return result;
}

static int restrict_process(void) {
    const char *scratch = getenv("HOME");
    const char *cache = getenv("IPSD_CACHE");
    if (scratch == NULL || cache == NULL) {
        return -1;
    }

    return ipsd_seatbelt_buckle_up(IPSD_R_LIBRARY, IPSD_R_HOME, scratch, cache);
}

int main(int argc, char *argv[]) {
    ipsd_init_tool(argc, argv);

    const bool check = argc > 1 && strcmp(argv[1], "--check") == 0;
    if (!check && (getenv("HOME") == NULL || chdir(getenv("HOME")) != 0)) {
        return EXIT_FAILURE;
    }

    /* Loading the default packages runs a shell, so the sandbox has to wait for them. */
    if (initialize() != 0 || (!check && restrict_process() != 0)) {
        return EXIT_FAILURE;
    }

    /* Keep user code out of the server log. */
    if (!check) {
        dup2(STDOUT_FILENO, STDERR_FILENO);
    }

    int result = run(check);
    Rf_endEmbeddedR(0);

    return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
