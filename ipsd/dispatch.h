#ifndef IPSD_DISPATCH_H
#define IPSD_DISPATCH_H

#include "articulate.h"

#include <stddef.h>

void ipsd_dispatch_interpreter_process(
  struct IPSD_Articulation *articulation,
  const char *request,
  size_t length
);

#endif /* IPSD_DISPATCH_H */
