#include "reachability.hpp"

#include <array>
#include <set>
#include <stdexcept>
#include <utility>

namespace amf {

tl::expected<ReachabilitySettings, std::string> parse_reachability(const nlohmann::json& setting) {
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    static const std::set<std::string> kKnown{"enabled",
                                              "t3512_s",
                                              "mobile_reachable_extra_s",
                                              "implicit_deregistration_s",
                                              "non_3gpp_implicit_deregistration_s"};
    for (const auto& [key, value] : setting.items()) {
        if (!kKnown.contains(key)) {
            return tl::unexpected("unknown setting " + key);
        }
    }
    ReachabilitySettings out;
    try {
        const auto seconds = [&](const char* name, std::chrono::seconds fallback) {
            const auto value = setting.value(name, static_cast<std::int64_t>(fallback.count()));
            constexpr std::int64_t kMost = 31LL * 320 * 3600; // the longest T3512 there is
            if (value < 1 || value > kMost) {
                throw std::invalid_argument(std::string(name) + " must be 1 to " +
                                            std::to_string(kMost));
            }
            return std::chrono::seconds(value);
        };
        out.enabled = setting.value("enabled", out.enabled);
        out.t3512 = seconds("t3512_s", out.t3512);
        out.mobile_reachable_extra =
            seconds("mobile_reachable_extra_s", out.mobile_reachable_extra);
        out.implicit_deregistration =
            seconds("implicit_deregistration_s", out.t3512 + std::chrono::minutes(4));
        out.non_3gpp_implicit_deregistration =
            seconds("non_3gpp_implicit_deregistration_s", out.non_3gpp_implicit_deregistration);
    } catch (const std::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    if (out.enabled && !gprs_timer_3(out.t3512).has_value()) {
        return tl::unexpected("t3512_s: a phone can only be told 1 to 31 times 2 s, 30 s, 1 min, "
                              "10 min, 1 h, 10 h or 320 h");
    }
    return out;
}

std::optional<std::uint8_t> gprs_timer_3(std::chrono::seconds value) {
    // Bits 6 to 8 of octet 3 and the unit they stand for, the shortest first.
    static constexpr std::array<std::pair<std::uint8_t, std::int64_t>, 7> kUnits{
        {{0b011, 2},
         {0b100, 30},
         {0b101, 60},
         {0b000, 600},
         {0b001, 3600},
         {0b010, 36000},
         {0b110, 1152000}}};
    constexpr std::int64_t kMostUnits = 31;
    for (const auto& [bits, unit] : kUnits) {
        const auto count = value.count() / unit;
        if (value.count() % unit == 0 && count >= 1 && count <= kMostUnits) {
            return static_cast<std::uint8_t>((bits << 5) | count);
        }
    }
    return std::nullopt;
}

void IdlePhones::forget(const std::string& supi) {
    const auto it = known_.find(supi);
    if (it != known_.end()) {
        of(it->second.first).erase(it->second.second);
        known_.erase(it);
    }
}

void IdlePhones::lost_connection(const std::string& supi, Access access, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    forget(supi);
    // The same wait for all of one access, so the list stays in order.
    auto& phones = of(access);
    phones.push_back({supi, now + settings_.silence(access)});
    known_.emplace(supi, std::pair{access, std::prev(phones.end())});
}

void IdlePhones::has_connection(const std::string& supi) {
    const std::lock_guard lock(mutex_);
    forget(supi);
}

std::vector<std::string> IdlePhones::silent(Clock::time_point now, std::size_t most) {
    const std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (auto* phones : {&three_gpp_, &non_3gpp_}) {
        while (out.size() < most && !phones->empty() && phones->front().until <= now) {
            out.push_back(phones->front().supi);
            known_.erase(out.back());
            phones->pop_front();
        }
    }
    return out;
}

std::size_t IdlePhones::size() {
    const std::lock_guard lock(mutex_);
    return known_.size();
}

} // namespace amf
