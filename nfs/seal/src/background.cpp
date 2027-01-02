#include "background.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

namespace seal {

using nlohmann::json;

namespace {

Refusal bad(const std::string& why, const std::string& where) {
    return {.status = 400, .why = why, .where = where};
}
// An offer without a limit is the fastest.
double speed_of(const json& policy) {
    constexpr auto kNoLimit = std::numeric_limits<double>::max() / 4;
    return policy.value("maxDownlinkBandwidth", kNoLimit) +
           policy.value("maxUplinkBandwidth", kNoLimit);
}

} // namespace

tl::expected<Costs, std::string> parse_costs(const json& setting) {
    Costs out;
    try {
        for (const auto& entry : setting) {
            if (!out.emplace(entry.at("rating_group").get<std::int64_t>(),
                             entry.at("cost").get<std::int64_t>())
                     .second) {
                return tl::make_unexpected("a rating group has one cost");
            }
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

json best_policy(const json& policies, const json& guidance, const Costs& costs) {
    // A rating group without a cost is the dearest: nobody gets it for being cheap.
    const auto cost_of = [&](const json& policy) {
        const auto it = costs.find(policy.at("ratingGroup").get<std::int64_t>());
        return it == costs.end() ? std::numeric_limits<std::int64_t>::max() : it->second;
    };
    const bool fast = guidance.is_object() &&
                      guidance.value("policyType", std::string{}) == "HIGH_THROUGHPUT_WITH_COST";
    json best;
    for (const auto& policy : policies) {
        if (fast && cost_of(policy) > guidance.at("cost").get<std::int64_t>()) {
            continue;
        }
        const auto rank = [&](const json& one) {
            return fast ? std::pair(-speed_of(one), static_cast<double>(cost_of(one)))
                        : std::pair(static_cast<double>(cost_of(one)), -speed_of(one));
        };
        if (best.is_null() || rank(policy) < rank(best)) {
            best = policy;
        }
    }
    return best;
}

tl::expected<BackgroundOrders::Offers, Refusal>
NefBackground::ask(const json& volume, const json& window, std::size_t phones) {
    json answer;
    auto uri = asking_.create("subscriptions",
                              {{"volumePerUE", volume},
                               {"desiredTimeWindow", window},
                               {"numberOfUEs", phones},
                               {"supportedFeatures", "0"}},
                              &answer);
    if (!uri.has_value()) {
        return tl::make_unexpected(uri.error());
    }
    return Offers{.uri = *std::move(uri),
                  .reference = answer.value("referenceId", std::string{}),
                  .policies = answer.value("transferPolicies", json::array())};
}

tl::expected<void, Refusal> NefBackground::choose(const std::string& uri, std::int64_t policy) {
    const auto chosen = asking_.send("PATCH", uri, {{"selectedPolicy", policy}});
    return chosen.has_value() ? tl::expected<void, Refusal>{} : tl::make_unexpected(chosen.error());
}

tl::expected<std::string, Refusal> NefBackground::apply(const std::string& gpsi,
                                                        const std::string& reference) {
    return applying_.create("subscriptions",
                            {{"gpsi", gpsi}, {"bdtRefId", reference}, {"suppFeat", "0"}});
}

bool NefBackground::cancel(const std::string& uri) {
    if (uri.find("/3gpp-bdt/") == std::string::npos) {
        return applying_.remove(uri);
    }
    // 0, no policy, gives its time window back; a DELETE alone leaves it booked.
    const auto freed = choose(uri, 0);
    return freed.has_value() ? asking_.remove(uri) : freed.error().status == 404;
}

std::optional<Refusal> BackgroundData::check(json& content) const {
    if (content.contains("valGroupId") == content.contains("valUeIds")) {
        return bad("it is for users or for a group", "/valGroupId");
    }
    const auto& window = content.at("desiredTimeWindow");
    const auto start = sbi_core::parse_rfc3339(window.at("startTime").get<std::string>());
    const auto stop = sbi_core::parse_rfc3339(window.at("stopTime").get<std::string>());
    if (!start.has_value() || !stop.has_value() || *stop <= *start || *stop <= Clock::now()) {
        return bad("it is no time in the future", "/desiredTimeWindow");
    }
    const auto& volume = content.at("dataVolUe");
    if (!volume.contains("totalVolume") && !volume.contains("downlinkVolume") &&
        !volume.contains("uplinkVolume")) {
        return bad("it says no volume", "/dataVolUe");
    }
    const auto guidance = content.value("policyGuidance", json::object());
    if (guidance.value("policyType", std::string{}) == "HIGH_THROUGHPUT_WITH_COST" &&
        !guidance.contains("cost")) {
        return bad("it needs the cost", "/policyGuidance/cost");
    }
    if (content.contains("suppFeat")) {
        content["suppFeat"] = "0";
    }
    return std::nullopt;
}

Who BackgroundData::who(const json& content) const {
    Who out{.group = content.value("valGroupId", std::string{})};
    for (const auto& id : content.value("valUeIds", json::array())) {
        out.users.push_back({{"valUeId", id}});
    }
    return out;
}

std::string BackgroundData::service(const json& content) const {
    return content.at("valServId").get<std::string>();
}

Clock::time_point BackgroundData::until(const json& content) const {
    const auto& window = content.contains("grantTimeWindow") ? content.at("grantTimeWindow")
                                                             : content.at("desiredTimeWindow");
    return sbi_core::parse_rfc3339(window.at("stopTime").get<std::string>())
        .value_or(Clock::time_point::min());
}

bool BackgroundData::same(const json& before, const json& after) const {
    return before == after;
}

tl::expected<std::string, Refusal> BackgroundData::agree(json& content, std::size_t phones) {
    content.erase("grantTimeWindow"); // the network says these
    content.erase("bdtPolRefId");
    const auto offers =
        orders_.ask(content.at("dataVolUe"), content.at("desiredTimeWindow"), phones);
    if (!offers.has_value()) {
        return tl::make_unexpected(offers.error());
    }
    const auto best =
        best_policy(offers->policies, content.value("policyGuidance", json()), costs_);
    auto refused =
        Refusal{.status = 403, .why = "the network offers no time that fits", .where = ""};
    if (!best.is_null() && !offers->reference.empty()) {
        const auto chosen = orders_.choose(offers->uri, best.at("bdtPolicyId").get<std::int64_t>());
        if (chosen.has_value()) {
            content["grantTimeWindow"] = best.at("timeWindow");
            content["bdtPolRefId"] = offers->reference;
            return offers->uri;
        }
        refused = chosen.error();
    }
    orders_.cancel(offers->uri); // the core forgets it with its time when this fails
    return tl::make_unexpected(refused);
}

tl::expected<std::string, Refusal> BackgroundData::order(const std::string& gpsi,
                                                         const json& content) {
    return orders_.apply(gpsi, content.at("bdtPolRefId").get<std::string>());
}

} // namespace seal
