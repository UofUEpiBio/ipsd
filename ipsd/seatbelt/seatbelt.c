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
