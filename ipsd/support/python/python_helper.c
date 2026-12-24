#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include "python_config.h"
#include "../../seatbelt/seatbelt.h"

#include <aux/entry.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int configure_matplotlib(bool check) {
    const char *directory = getenv(check ? "IPSD_CACHE" : "HOME");
    if (directory == NULL || setenv("MPLCONFIGDIR", directory, 1) != 0) {
        return -1;
    }

    return setenv("MPLBACKEND", "Agg", 1);
}

static int check_version(void) {
    const char *expected = IPSD_PY_VERSION ".";

    if (
      strncmp(Py_GetVersion(), expected, strlen(expected)) != 0
      || access(IPSD_PY_VENV "/lib/python" IPSD_PY_VERSION, R_OK) != 0
    ) {
        fprintf(stderr, "ipsd: built for Python %s, rebuild against this venv\n", IPSD_PY_VERSION);

        return -1;
    }

    return 0;
}

static int initialize(void) {
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);
    config.write_bytecode = 0;

    PyStatus status
      = PyConfig_SetBytesString(&config, &config.executable, IPSD_PY_VENV "/bin/python");
    if (!PyStatus_Exception(status)) {
        status = Py_InitializeFromConfig(&config);
    }

    PyConfig_Clear(&config);
    if (PyStatus_Exception(status)) {
        fprintf(stderr, "ipsd: failed to initialize Python: %s\n", status.err_msg);

        return -1;
    }

    return 0;
}

static int run(bool check) {
    int result = -1;
    PyObject *module = NULL;
    PyObject *value = NULL;

    PyObject *code
      = Py_CompileString((const char *)ipsd_runner_source, "ipsd_runner", Py_file_input);
    if (code != NULL) {
        module = PyImport_ExecCodeModule("ipsd_runner", code);
    }

    if (module != NULL) {
        value = PyObject_CallMethod(module, "main", "is", check, IPSD_PY_FINGERPRINT);
    }

    if (value != NULL) {
        result = 0;
    } else {
        PyErr_Print();
    }

    Py_XDECREF(value);
    Py_XDECREF(module);
    Py_XDECREF(code);

    return result;
}

int main(int argc, char *argv[]) {
    ipsd_init_tool(argc, argv);

    const bool check = argc > 1 && strcmp(argv[1], "--check") == 0;
    if (check) {
        if (check_version() != 0) {
            return EXIT_FAILURE;
        }
    } else {
        const char *scratch = getenv("HOME");
        const char *cache = getenv("IPSD_CACHE");
        if (
          scratch == NULL || cache == NULL || chdir(scratch) != 0
          || ipsd_seatbelt_buckle_up(IPSD_PY_VENV, IPSD_PY_BASE_PREFIX, scratch, cache) != 0
        ) {
            return EXIT_FAILURE;
        }
    }

    if (configure_matplotlib(check) != 0 || initialize() != 0) {
        return EXIT_FAILURE;
    }

    /* Keep user code out of the server log. */
    if (!check) {
        dup2(STDOUT_FILENO, STDERR_FILENO);
    }

    int result = run(check);
    Py_FinalizeEx();

    return result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
