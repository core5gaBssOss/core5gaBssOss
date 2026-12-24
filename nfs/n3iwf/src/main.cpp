// N3IWF: untrusted non-3GPP access, TS 23.501 V19.8.0 4.2.8 and 6.2.9, TS 24.502 V19.4.0
// (NWu), TS 29.413 V19.0.0 (N2). It has no service-based interface, so no OpenAPI file.
#include "non3gpp_gateway/server.hpp"

int main() {
    return non3gpp::run_gateway("n3iwf", false, CONFIG_DIR);
}
