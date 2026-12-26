#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <tl/expected.hpp>

#include "non3gpp_gateway/radius.hpp"

namespace nssaaf {

namespace radius = non3gpp::radius;

// The AAA server of a slice, or the proxy (AAA-P) in front of it.
struct AaaServer {
    std::string host;
    std::uint16_t port = 1812;
    radius::Bytes secret;
};

struct AaaTimes {
    std::chrono::milliseconds answer{2000}; // then the request is sent again
    int attempts = 3;
};

enum class AaaFailure { Unreachable, NoAnswer };

// One Access-Request and its answer (RFC 2865, RFC 3579). From its own UDP port, so requests of
// several phones do not share the 256 identifiers.
tl::expected<radius::Received, AaaFailure>
ask_aaa(const AaaServer& server, radius::AccessRequest request, const AaaTimes& times);

} // namespace nssaaf
