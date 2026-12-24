#include "articulate.h"
#include "seatbelt/seatbelt.h"
#include "dispatch.h"
#include "support/support.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <getopt.h>
#include <pthread.h>
#include <signal.h>
#include <aux/complain.h>
#include <aux/entry.h>
#include <aux/memory/libc.h>
#include <aux/memory/memory.h>

#include <arpa/inet.h>
#include <microhttpd.h>
#include <netinet/in.h>
#include <stdint.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

static struct MHD_Daemon *daemon_oth;

#define MAX_REQUEST (32 * 1024 * 1024)
#define MAX_THREADS 1024
#define MAX_TIMEOUT 86400
#define MAX_MEMORY (1024 * 1024)
#define CONNECTION_TIMEOUT 30U

#define DEFAULT_ADDRESS "0.0.0.0"
#define DEFAULT_PORT 8080
#define DEFAULT_TIMEOUT 30
#define DEFAULT_MEMORY 1024

struct Request {
    char *data;
    size_t length;
    bool too_large;
};

static struct IPSD_Allocator allocator;

/* A thread pool would queue requests behind a busy thread, so count the running ones instead. */
static pthread_mutex_t slot_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t slot_freed = PTHREAD_COND_INITIALIZER;
static unsigned int free_slots;

static void acquire_slot(void) {
    pthread_mutex_lock(&slot_lock);
    while (free_slots == 0) {
        pthread_cond_wait(&slot_freed, &slot_lock);
    }

    free_slots--;
    pthread_mutex_unlock(&slot_lock);
}

static void release_slot(void) {
    pthread_mutex_lock(&slot_lock);
    free_slots++;
    pthread_cond_signal(&slot_freed);
    pthread_mutex_unlock(&slot_lock);
}

static enum MHD_Result respond_with_status(struct MHD_Connection *connection, int status_code) {
    struct IPSD_Articulation articulation;

    ipsd_articulation_from_status_code(&articulation, status_code);

    return ipsd_send_articulation(connection, &articulation);
}

static enum MHD_Result
respond_with_message(struct MHD_Connection *connection, int status_code, const char *message) {
    struct IPSD_Articulation articulation;

    ipsd_articulation_with_custom_message(&articulation, status_code, message);

    return ipsd_send_articulation(connection, &articulation);
}

static void request_completed(
  void *cls,
  struct MHD_Connection *connection,
  void **con_cls,
  enum MHD_RequestTerminationCode code
) {
    struct Request *request = *con_cls;
    if (request == NULL) {
        return;
    }

    ipsd_free(&allocator, request->data);
    ipsd_free(&allocator, request);
    *con_cls = NULL;
}

static enum MHD_Result answer_to_connection(
  void *cls,
  struct MHD_Connection *connection,
  const char *url,
  const char *method,
  const char *version,
  const char *upload_data,
  size_t *upload_data_size,
  void **con_cls
) {
    /* We don't have any endpoints besides the one, and we only accept post. */
    if (strcmp(method, "POST") != 0) {
        return respond_with_status(connection, MHD_HTTP_METHOD_NOT_ALLOWED);
    }

    if (strcmp(url, "/execute/" IPSD_LANGUAGE) != 0) {
        if (strncmp(url, "/execute/", strlen("/execute/")) == 0) {
            return respond_with_message(
              connection,
              MHD_HTTP_NOT_FOUND,
              "ipsd was not built for this language, use /execute/" IPSD_LANGUAGE
            );
        }

        return respond_with_status(connection, MHD_HTTP_NOT_FOUND);
    }

    struct Request *request = *con_cls;
    if (request == NULL) {
        request = ipsd_alloc(&allocator, sizeof(*request));
        *request = (struct Request) {.data = ipsd_alloc(&allocator, 1)};
        *con_cls = request;

        return MHD_YES;
    }

    /* Accumulate POST data */
    if (*upload_data_size > 0) {
        if (request->too_large || *upload_data_size > MAX_REQUEST - request->length) {
            request->too_large = true;
        } else {
            request->data
              = ipsd_realloc(&allocator, request->data, request->length + *upload_data_size);
            memcpy(request->data + request->length, upload_data, *upload_data_size);
            request->length += *upload_data_size;
        }

        *upload_data_size = 0;

        return MHD_YES;
    }

    if (request->too_large) {
        return respond_with_status(connection, MHD_HTTP_CONTENT_TOO_LARGE);
    }

    ipsd_info("[%s : %s@%s]", method, version, url);

    struct IPSD_Articulation articulation;

    acquire_slot();
    ipsd_dispatch_interpreter_process(&articulation, request->data, request->length);
    release_slot();

    return ipsd_send_articulation(connection, &articulation);
}

struct Options {
    const char *address;
    uint16_t port;
    unsigned int timeout;
    unsigned int threads;
    unsigned int memory;
};

union Address {
    struct sockaddr any;
    struct sockaddr_in v4;
    struct sockaddr_in6 v6;
};

static unsigned int default_threads(void) {
    long count = sysconf(_SC_NPROCESSORS_ONLN);

    return count > 0 ? count : 1;
}

static void usage(FILE *stream) {
    fprintf(
      stream,
      "Usage: %s [-a IP] [-p PORT] [-T SECONDS] [-t THREADS] [-m MIB]\n"
      "Options: --address/-a, --port/-p, --timeout/-T, --threads/-t, --memory/-m, --help/-h\n"
      "Defaults: " DEFAULT_ADDRESS
      " port %d, %d second timeout, %d MiB of memory, one thread per CPU\n",
      ipsd_get_progname(),
      DEFAULT_PORT,
      DEFAULT_TIMEOUT,
      DEFAULT_MEMORY
    );
}

static long parse_number(const char *text, const char *name, long maximum) {
    char *end;
    long value = strtol(text, &end, 10);
    if (end == text || *end != '\0' || value < 1 || value > maximum) {
        ipsd_error("%s must be between 1 and %ld", name, maximum);
        exit(EXIT_FAILURE);
    }

    return value;
}

static struct Options parse_arguments(int argc, char *argv[]) {
    static const struct option long_options[] = {
      {"address", required_argument, NULL, 'a'},
      {"port", required_argument, NULL, 'p'},
      {"timeout", required_argument, NULL, 'T'},
      {"threads", required_argument, NULL, 't'},
      {"memory", required_argument, NULL, 'm'},
      {"help", no_argument, NULL, 'h'},
      {NULL, 0, NULL, 0},
    };

    struct Options options = {
      .address = DEFAULT_ADDRESS,
      .port = DEFAULT_PORT,
      .timeout = DEFAULT_TIMEOUT,
      .threads = default_threads(),
      .memory = DEFAULT_MEMORY,
    };
    int option;

    while ((option = getopt_long(argc, argv, "a:p:T:t:m:h", long_options, NULL)) != -1) {
        switch (option) {
        case 'a':
            options.address = optarg;
            break;

        case 'p':
            options.port = parse_number(optarg, "port", UINT16_MAX);
            break;

        case 'T':
            options.timeout = parse_number(optarg, "timeout", MAX_TIMEOUT);
            break;

        case 't':
            options.threads = parse_number(optarg, "thread count", MAX_THREADS);
            break;

        case 'm':
            options.memory = parse_number(optarg, "memory limit", MAX_MEMORY);
            break;

        case 'h':
            usage(stdout);
            exit(EXIT_SUCCESS);

        default:
            usage(stderr);
            exit(EXIT_FAILURE);
        }
    }

    if (optind != argc) {
        usage(stderr);
        exit(EXIT_FAILURE);
    }

    return options;
}

/* Returns the MHD flags the address needs. */
static unsigned int parse_address(const struct Options *options, union Address *address) {
    *address = (union Address) {0};

    if (inet_pton(AF_INET, options->address, &address->v4.sin_addr) == 1) {
        address->v4.sin_family = AF_INET;
        address->v4.sin_port = htons(options->port);

        return 0;
    }

    if (inet_pton(AF_INET6, options->address, &address->v6.sin6_addr) == 1) {
        address->v6.sin6_family = AF_INET6;
        address->v6.sin6_port = htons(options->port);

        return MHD_USE_IPv6;
    }

    ipsd_error("not an IP address: %s", options->address);
    exit(EXIT_FAILURE);
}

int main(int argc, char *argv[]) {
    ipsd_init_tool(argc, argv);
    const struct Options options = parse_arguments(argc, argv);

    union Address address;
    const unsigned int address_flags = parse_address(&options, &address);

    ipsd_seatbelt_issue_relavent_warnings();

    static struct IPSD_LibcData libc_data;
    ipsd_init_libc_allocator(&allocator, &libc_data);

    if (ipsd_support_start(options.timeout, (uint64_t)options.memory * 1024 * 1024) != 0) {
        return EXIT_FAILURE;
    }

    free_slots = options.threads;

    /* Blocked before any thread exists, so that only sigwait() below ever receives them. */
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &signals, NULL);

    daemon_oth = MHD_start_daemon(
      MHD_USE_THREAD_PER_CONNECTION | MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_DEBUG
        | address_flags,
      options.port,
      NULL,
      NULL,
      &answer_to_connection,
      NULL,
      MHD_OPTION_SOCK_ADDR,
      &address.any,
      MHD_OPTION_CONNECTION_TIMEOUT,
      CONNECTION_TIMEOUT,
      MHD_OPTION_NOTIFY_COMPLETED,
      &request_completed,
      NULL,
      MHD_OPTION_END
    );

    if (NULL == daemon_oth) {
        return EXIT_FAILURE;
    }

    /* Daemon runs in the background, so we just fake it being in the forefront of our minds. */
    ipsd_info(
      "up on %s port %u with %u threads, send signal to terminate.",
      options.address,
      options.port,
      options.threads
    );

    int received;
    sigwait(&signals, &received);
    ipsd_info("qualifying signal caught, slaying the daemon.");

    MHD_stop_daemon(daemon_oth);

    ipsd_support_stop();

    return EXIT_SUCCESS;
}
