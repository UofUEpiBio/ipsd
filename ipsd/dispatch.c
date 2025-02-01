#include "dispatch.h"
#include "support/support.h"

#include <stdlib.h>
#include <microhttpd.h>

void ipsd_dispatch_interpreter_process(
  struct IPSD_Articulation *articulation,
  const char *request,
  size_t length
) {
    struct IPSD_SupportResult result;

    ipsd_support_run(request, length, &result);

    if (result.status == MHD_HTTP_OK) {
        articulation->type = IPSD_ARTICULATION_JSON;
        articulation->code = MHD_HTTP_OK;
        articulation->response
          = MHD_create_response_from_buffer(result.length, result.body, MHD_RESPMEM_MUST_COPY);
    } else {
        ipsd_articulation_from_status_code(articulation, result.status);
    }

    free(result.body);
}
