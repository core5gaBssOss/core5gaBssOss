#pragma once

// ADR-1095: what the PCF decides on multicast and broadcast sessions, TS 23.247 V19.3.0 7.1.1.3,
// steps 16 and 25, and TS 29.537 V19.4.0.
//
// DISCLOSED: the permissions are the PCF's own settings, not those of the UDR. The PCF does not
// register at the BSF that it has a session, which a network with one PCF does not need.

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <mutex>
#include <tl/expected.hpp>

#include "mbs_policy/decision.hpp"

namespace pcf {

class MbsDecisions {
public:
    // Both throw std::runtime_error for settings that cannot be used.
    explicit MbsDecisions(const nlohmann::json& settings);
    void take(const nlohmann::json& settings);

    // MbsPolicyDecision for an object that may have `mbsServInfo`: null without it.
    tl::expected<nlohmann::json, sbi_core::http2::Response>
    decide(const nlohmann::json& with_service) const;

private:
    mutable std::mutex mutex_;
    mbs_policy::Rules rules_;
};

} // namespace pcf
