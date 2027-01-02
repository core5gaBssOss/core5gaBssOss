#pragma once

// Error responses of the project-internal order API, /provisioning/v1/customerOrder (ADR-0615,
// BSS SBI-03 PR 2). That API is not a TM Forum API and not a 3GPP SBI API, so (ADR-0612 Q5) it
// keeps a ProblemDetails body {status, title, detail} but never carries a TS 29.500 `cause`: the
// 3GPP application error vocabulary belongs to 3GPP SBI APIs only.

#include "sbi_core/http2_server.hpp"

#include <string>

namespace provisioning::order_api {

// POST body that is not JSON. Fixed detail: the parse error's text can quote the input, and the
// body carries SIM keys.
sbi_core::http2::Response malformed_body();

// POST order the store rejected; `detail` is ProvisionResult::error (never carries K/OPc).
sbi_core::http2::Response order_rejected(const std::string& detail);

// An order that is valid but not possible for this customer now (ADR-0876).
sbi_core::http2::Response order_conflict(const std::string& detail);

// POST /provisioning/v1/customerChange for a customer nobody has activated.
sbi_core::http2::Response customer_not_found();

// GET /provisioning/v1/customerOrder/{id} for an unknown id.
sbi_core::http2::Response order_not_found();

// No shared balance of that name (ADR-0987).
sbi_core::http2::Response company_not_found();

// The UDR does not take or show it (ADR-1065).
sbi_core::http2::Response udr_unavailable();

// Nothing was done; the same order may be sent again (ADR-1082).
sbi_core::http2::Response unavailable(const std::string& detail);

// No purse of that name (ADR-1002).
sbi_core::http2::Response purse_not_found();

} // namespace provisioning::order_api
