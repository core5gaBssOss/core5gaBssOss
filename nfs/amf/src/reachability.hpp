// AMF -- phones that have fallen silent (ADR-0960, TS 24.501 V19.8.0 5.3.7).
//
// A phone without a connection proves with a periodic registration, every T3512, that it is still
// there. When it does not, the AMF deregisters it: after the mobile reachable timer and then the
// implicit de-registration timer. Without that, a phone that vanished keeps its PDU sessions, its
// place in the slice and its reserved credit for ever.
#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <unordered_map>
#include <vector>

#include "access.hpp"

namespace amf {

// The `reachability` setting.
struct ReachabilitySettings {
    bool enabled = false;
    // Told to each phone. Without that a phone keeps the value it was told last, or 54 minutes.
    std::chrono::seconds t3512{std::chrono::hours(1)};
    // "by default, the mobile reachable timer is 4 minutes greater than the value of timer T3512".
    std::chrono::seconds mobile_reachable_extra{std::chrono::minutes(4)};
    // Network dependent; 4 minutes greater than T3512 when it is not given.
    std::chrono::seconds implicit_deregistration{std::chrono::minutes(64)};
    // Over non-3GPP access, by default 4 minutes greater than the UE's own timer of 54 minutes.
    std::chrono::seconds non_3gpp_implicit_deregistration{std::chrono::minutes(58)};

    // How long a phone may be without a connection.
    std::chrono::seconds silence(Access access) const {
        return access == Access::NonThreeGpp
                   ? non_3gpp_implicit_deregistration
                   : t3512 + mobile_reachable_extra + implicit_deregistration;
    }
};

tl::expected<ReachabilitySettings, std::string> parse_reachability(const nlohmann::json& setting);

// The octet of a GPRS timer 3 (TS 24.008 V19.5.0 10.5.7.4a), or nothing when it cannot say exactly
// this value.
std::optional<std::uint8_t> gprs_timer_3(std::chrono::seconds value);

// The registered phones that have no connection, and since when.
class IdlePhones {
public:
    using Clock = std::chrono::steady_clock;

    explicit IdlePhones(ReachabilitySettings settings) : settings_(settings) {}

    void lost_connection(const std::string& supi, Access access, Clock::time_point now);
    void has_connection(const std::string& supi);
    // At most `most` of those that were silent for too long. They are forgotten here.
    std::vector<std::string> silent(Clock::time_point now, std::size_t most);
    std::size_t size();

private:
    struct Phone {
        std::string supi;
        Clock::time_point until;
    };
    using Phones = std::list<Phone>; // the longest silent one first
    Phones& of(Access access) { return access == Access::NonThreeGpp ? non_3gpp_ : three_gpp_; }
    void forget(const std::string& supi);

    const ReachabilitySettings settings_;
    std::mutex mutex_;
    Phones three_gpp_, non_3gpp_;
    std::unordered_map<std::string, std::pair<Access, Phones::iterator>> known_;
};

} // namespace amf
