#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace uas {

// SLAR and C2AR of the Service-level-AA response, TS 24.501 V19.8.0 table 9.11.2.14.1. The table
// prints the bits as "1 2"; they are read here as everywhere else in the TS, bit 2 first.
enum class AaResult : std::uint8_t { NoInformation = 0, Successful = 1, Failed = 2 };

// TS 24.501 table 9.11.2.15.1.
inline constexpr std::uint8_t kUuaaPayload = 1;
inline constexpr std::uint8_t kC2Payload = 2;

struct AaPayload {
    std::optional<std::uint8_t> type;
    std::vector<std::uint8_t> data;
};

// There is something, and all of it is for C2 authorization.
bool only_for_c2(const std::vector<AaPayload>& payloads);

// The contents of a Service-level-AA container, TS 24.501 9.11.2.10.
struct ServiceLevelAa {
    std::string device_id;      // the CAA-level UAV ID; empty when absent
    std::string server_address; // an FQDN or an IP address as text; empty when absent
    std::vector<AaPayload> payloads;
    AaResult result = AaResult::NoInformation;
    AaResult c2_result = AaResult::NoInformation;
    bool pending = false;
};

// Unknown parameters are passed over. nullopt: a length goes past the end, a mandatory length is
// wrong, or text is not usable as an identity or address.
std::optional<ServiceLevelAa> decode_service_level_aa(std::span<const std::uint8_t> contents);

// The contents without IEI and length. The server address is not written: the network sends none.
std::vector<std::uint8_t> encode_service_level_aa(const ServiceLevelAa& aa);

} // namespace uas
