#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

// From an MbsServiceInfo (TS 29.571) to an MbsPolicyDecision (TS 29.537 V19.4.0, 6.1.6.2.3):
// TS 23.247 V19.3.0 6.10 and 6.14.
namespace mbs_policy {

// One entry of the setting `mbs_qualities`: what the operator offers under a name.
struct Quality {
    std::string name;                     // the `qosRef` of an application
    std::vector<std::string> media_types; // MediaType of TS 29.514 that get it without a name
    int five_qi = 0;
    int priority = 0;             // of allocation and retention, 1 is the highest
    std::uint64_t guaranteed = 0; // bit/s; 0: the application says it, or there is none
    std::uint64_t most = 0;       // bit/s
};
struct Rules {
    std::vector<Quality> qualities;
    std::uint64_t most_of_session = 0; // bit/s of all flows together; 0: no limit
};

// The error says what is wrong.
tl::expected<std::vector<Quality>, std::string> parse_qualities(const nlohmann::json& setting);

// The settings `mbs_qualities` and `mbs_session_max_mbit_per_s`. Throws std::runtime_error for what
// cannot be used.
Rules rules_of(const nlohmann::json& settings);

struct Refusal {
    int status = 0;
    std::string cause; // TS 29.532 table 6.2.7.3-1, TS 29.537
    std::string why;
};

// `service_info`: MbsServiceInfo.
tl::expected<nlohmann::json, Refusal> decide(const Rules& rules,
                                             const nlohmann::json& service_info);

// BitRate of TS 29.571, such as "1.5 Mbps", in bit/s.
std::optional<std::uint64_t> bits_per_second(const std::string& bit_rate);
std::string bit_rate(std::uint64_t bits_per_second);

// Resource type of a standardized 5QI, TS 23.501 table 5.7.4-1: GBR or delay-critical GBR.
bool is_guaranteed(int five_qi);

} // namespace mbs_policy
