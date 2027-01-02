#pragma once

// The two ways to the quality of a session (ADR-1095): TS 23.247 V19.3.0 7.1.1.3 with a PCF, and
// 7.1.1.2, step 13, without.

#include "sbi_core/http2_client.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "mbs_policy/decision.hpp"
#include "sessions.hpp"

namespace mbsmf {

using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
    const std::string& method, const std::string& url, const std::string& body)>;

// The PCF that the NRF at `nrf_base` names, Npcf_MBSPolicyControl of TS 29.537. Without an answer
// of it there is no session.
Policies policies_of_pcf(std::string nrf_base, Send send);

// The operator's own qualities, which may change.
class OwnRules {
public:
    explicit OwnRules(mbs_policy::Rules rules) : rules_(std::move(rules)) {}
    void set(mbs_policy::Rules rules);
    tl::expected<nlohmann::json, Refusal> decide(const nlohmann::json& service_info) const;

private:
    mutable std::mutex mutex_;
    mbs_policy::Rules rules_;
};
Policies own_policies(const std::shared_ptr<OwnRules>& rules);

} // namespace mbsmf
