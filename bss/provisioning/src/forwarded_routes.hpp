#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <functional>
#include <string>
#include <tl/expected.hpp>

// ADR-1083: the part of our API whose data belongs to the balance management. Operators and the
// console keep one address; the request goes on as it is, and so does the answer.
namespace provisioning {

void add_forwarded_routes(sbi_core::http2::Server& server,
                          std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
                              const sbi_core::http2::ClientRequest&)> send,
                          const std::string& balance_management);

} // namespace provisioning
