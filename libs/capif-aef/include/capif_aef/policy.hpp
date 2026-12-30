#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "TS29222_CAPIF_Access_Control_Policy_API.hpp"

// Access control of service API invocations (TS 23.222 8.17) by the policy that the CAPIF core
// function gives the API exposing function (TS 29.222 table 8.6.4.2.3-1).
namespace capif {

enum class Refusal : std::uint8_t { TooMany, TooFast, NotNow };

class PolicyGate {
public:
    using Clock = std::chrono::system_clock;

    // Counts the invocation and allows it, or says why not. A refused one is not counted.
    std::optional<Refusal> admit(const sbi_gen::ApiInvokerPolicy& policy,
                                 const std::string& invoker_id,
                                 const std::string& api_name,
                                 Clock::time_point now);

    // The invocations so far, which "allowedTotalInvocations" bounds across a restart.
    [[nodiscard]] nlohmann::json totals() const;
    void restore(const nlohmann::json& totals);
    void forget(const std::string& invoker_id);

private:
    struct Use {
        std::int64_t total = 0;
        double left = 0; // of this second's share
        Clock::time_point at;
        bool started = false;
    };
    mutable std::mutex mutex_;
    std::map<std::pair<std::string, std::string>, Use> uses_;
};

} // namespace capif
