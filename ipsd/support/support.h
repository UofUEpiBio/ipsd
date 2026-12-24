#ifndef IPSD_SUPPORT_H
#define IPSD_SUPPORT_H

#include <stddef.h>
#include <stdint.h>

struct IPSD_SupportResult {
    int status;
    char *body;
    size_t length;
};

/* Implemented by whichever language IPSD was built for. */
int ipsd_support_start(unsigned int timeout, uint64_t memory);
void ipsd_support_stop(void);
void ipsd_support_run(const char *request, size_t length, struct IPSD_SupportResult *result);

#endif /* IPSD_SUPPORT_H */
