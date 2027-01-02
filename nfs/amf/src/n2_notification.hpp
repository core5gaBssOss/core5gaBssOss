#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace amf {

// Posts `data` and the binary part "n2" that it names, up to three times (ADR-0910, ADR-0980).
// Without `ngap`: only `data`.
void post_n2(sbi_core::http2::Client& client,
             const std::string& uri,
             const nlohmann::json& data,
             const std::vector<std::uint8_t>& ngap);

// A GlobalRanNodeId or a Tai as one text, whatever the case of its hexadecimal digits.
std::string lower_case(const nlohmann::json& value);

} // namespace amf
