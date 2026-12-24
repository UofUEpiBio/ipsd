#include "../seatbelt.h"

#if defined(IPSD_SEATBELT_USE_NONE)
#include <aux/complain.h>

int ipsd_seatbelt_buckle_up(
  const char *venv,
  const char *prefix,
  const char *scratch,
  const char *cache
) {
    return 0;
}

#endif /* IPSD_SEATBELT_USE_NONE */
