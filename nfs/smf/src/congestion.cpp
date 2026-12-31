#include "congestion.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <random>
#include <utility>

namespace smf::congestion {

namespace {

using nlohmann::json;

constexpr std::uint8_t kInsufficientResources = 26;
constexpr std::uint8_t kInsufficientResourcesForSliceAndDnn = 67;
constexpr std::uint8_t kInsufficientResourcesForSlice = 69;

// TS 24.008 table 10.5.163a: bits 8 to 6 the unit, bits 5 to 1 how many.
struct Unit {
    std::int64_t seconds;
    std::uint8_t code;
};
constexpr std::array<Unit, 6> kUnits{{{2, 3}, {30, 4}, {60, 5}, {600, 0}, {3600, 1}, {36000, 2}}};
constexpr std::int64_t kMost = 31;

std::int64_t random(std::int64_t from, std::int64_t to) {
    thread_local std::mt19937_64 engine{std::random_device{}()};
    return std::uniform_int_distribution<std::int64_t>(from, to)(engine);
}

} // namespace

BackOff back_off(std::chrono::seconds wanted) {
    const auto asked = std::clamp<std::int64_t>(wanted.count(), 1, kLongest.count());
    std::int64_t best = std::numeric_limits<std::int64_t>::max();
    BackOff found;
    for (const auto& unit : kUnits) {
        const auto count = (asked + unit.seconds - 1) / unit.seconds;
        if (count <= kMost && count * unit.seconds < best) {
            best = count * unit.seconds;
            found = {static_cast<std::uint8_t>(unit.code << 5 | count), std::chrono::seconds(best)};
        }
    }
    return found;
}

tl::expected<std::vector<Limit>, std::string> parse_limits(const json& config) {
    std::vector<Limit> limits;
    const auto wrong = [&](const std::string& what) {
        return tl::unexpected("congestion_control[" + std::to_string(limits.size()) + "]: " + what);
    };
    for (const auto& one : config.value("congestion_control", json::array())) {
        try {
            Limit limit;
            limit.dnn = one.value("dnn", std::string{});
            limit.snssai = one.value("snssai", json());
            limit.requests_per_minute = one.at("sessions_per_minute").get<int>();
            limit.shortest =
                std::chrono::seconds(one.at("back_off_seconds").at("from").get<std::int64_t>());
            limit.longest =
                std::chrono::seconds(one.at("back_off_seconds").at("to").get<std::int64_t>());
            if (limit.dnn.empty() && limit.snssai.is_null()) {
                return wrong("a dnn, an snssai or both must be named");
            }
            if (limit.requests_per_minute < 0 || limit.shortest.count() < 1 ||
                limit.longest < limit.shortest || limit.longest > kLongest) {
                return wrong("sessions_per_minute from 0 on; back_off_seconds from 1 to " +
                             std::to_string(kLongest.count()) + ", \"from\" not above \"to\"");
            }
            limits.push_back(std::move(limit));
        } catch (const json::exception& e) {
            return wrong(e.what());
        }
    }
    return limits;
}

Control::Control(std::vector<Limit> limits, Pick pick)
    : pick_(pick ? std::move(pick) : Pick(random)) {
    for (auto& limit : limits) {
        watched_.push_back({.limit = std::move(limit), .since = {}, .requests = 0});
    }
}

void Control::take(std::vector<Limit> limits) {
    const std::lock_guard lock(mutex_);
    std::vector<Watched> now;
    for (auto& limit : limits) {
        const auto before = std::ranges::find_if(watched_, [&](const Watched& one) {
            return one.limit.dnn == limit.dnn && one.limit.snssai == limit.snssai;
        });
        Watched next;
        if (before != watched_.end()) {
            next = *before;
        }
        next.limit = std::move(limit);
        now.push_back(std::move(next));
    }
    watched_ = std::move(now);
}

std::optional<Refusal>
Control::ask(const std::string& dnn, const json& snssai, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    std::vector<Watched*> concerned;
    for (auto& one : watched_) {
        const auto& limit = one.limit;
        if ((!limit.dnn.empty() && limit.dnn != dnn) ||
            (!limit.snssai.is_null() && limit.snssai != snssai)) {
            continue;
        }
        if (now - one.since >= std::chrono::minutes(1)) {
            one.since = now;
            one.requests = 0;
        }
        if (one.requests >= limit.requests_per_minute) {
            const bool by_slice = !limit.snssai.is_null();
            return Refusal{.sm_cause = !by_slice           ? kInsufficientResources
                                       : limit.dnn.empty() ? kInsufficientResourcesForSlice
                                                           : kInsufficientResourcesForSliceAndDnn,
                           .back_off = back_off(std::chrono::seconds(
                               pick_(limit.shortest.count(), limit.longest.count()))),
                           .by_slice = by_slice};
        }
        concerned.push_back(&one);
    }
    for (auto* one : concerned) {
        ++one->requests;
    }
    return std::nullopt;
}

} // namespace smf::congestion
