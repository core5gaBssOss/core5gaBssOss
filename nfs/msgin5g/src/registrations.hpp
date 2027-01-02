#pragma once

// The applications that are registered (MSGS_ASRegistration, TS 29.538 V19.4.0 5.2).

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "ue_tracking/mailbox.hpp"
#include "ue_tracking/resources.hpp"

namespace msgin5g {

using Clock = std::chrono::system_clock;
using ue_tracking::Refusal;

class Registrations {
public:
    Registrations(nf_config::StateMap& state, std::size_t most, std::chrono::seconds longest);

    struct Made {
        std::string id;
        Clock::time_point until;
    };
    // `body`: ASRegistration. A new one of the same application takes the place of the old one.
    tl::expected<Made, Refusal> add(const nlohmann::json& body, Clock::time_point now);
    // The service ID of a registration.
    std::optional<std::string> application_of(const std::string& id, Clock::time_point now) const;
    void remove(const std::string& id);

    struct Registered {
        std::string target_uri; // may be empty
    };
    std::optional<Registered> find(const std::string& as_svc_id, Clock::time_point now) const;

private:
    void sweep(Clock::time_point now);

    ue_tracking::Resources all_;
    const std::chrono::seconds longest_;
};

} // namespace msgin5g
