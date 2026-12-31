#pragma once

#include "sbi_core/http2_client.hpp"

#include <string>
#include <tl/expected.hpp>

namespace chf {

// ADR-1054: a request to the balance system that decides on a grant. One whose connection breaks is
// sent once more, or the customer gets no units for it; one that timed out is not. Only for a GET,
// or with an idempotency-key: the first may have been carried out, and then its answer comes again.
// What went wrong is logged.
tl::expected<sbi_core::http2::ClientResponse, std::string>
ask_balance(sbi_core::http2::Client& client, const sbi_core::http2::ClientRequest& request);

} // namespace chf
