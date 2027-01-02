#include "policies.hpp"

#include <algorithm>
#include <limits>
#include <numeric>

namespace sealdd {

using nlohmann::json;

namespace {

Refusal none() {
    return {.status = 404, .why = "there is no such policy", .where = ""};
}
Refusal cannot(const std::string& what) {
    return {.status = 403, .why = "this server cannot enforce " + what, .where = ""};
}

} // namespace

std::optional<Refusal>
Policies::check(const Services& services, const std::string& caller, const json& content) {
    const auto ids = content.at("appTrafficIds").get<std::vector<std::string>>();
    const auto own = mine(services, caller, ids);
    if (ids.empty()) {
        return bad("it names no service", "/appTrafficIds");
    }
    if (own.size() != ids.size()) {
        return Refusal{
            .status = 403, .why = "the caller does not act for all of these services", .where = ""};
    }
    if (content.contains("valTargetId") && std::ranges::any_of(own, [&](const Service* one) {
            return one->find(content.at("valTargetId")) == nullptr;
        })) {
        return Refusal{.status = 403, .why = "it is no user of this service", .where = ""};
    }
    if (content.contains("sliceId") || content.contains("multimodsddPol")) {
        return cannot(content.contains("sliceId") ? "a policy for one slice"
                                                  : "policies for flows that belong together");
    }
    if (!content.contains("sealddPol")) {
        return bad("it has no policy", "/sealddPol");
    }
    const auto& policy = content.at("sealddPol");
    for (const auto& [name, what] :
         {std::pair{"qualOptPol", "a policy for better quality than is needed (qualOptPol)"},
          std::pair{"geoPol", "a policy by place (geoPol)"},
          std::pair{"non3gppAccMeasPol", "a policy for other access than 3GPP"}}) {
        if (policy.contains(name)) {
            return cannot(what);
        }
    }
    if (policy.contains("tempPol")) {
        const auto& times = policy.at("tempPol");
        if (times.contains("schedule") == times.contains("timeWindow")) {
            return bad("it is a schedule or a time window", "/sealddPol/tempPol");
        }
        if (!is_time(times, Clock::now())) {
            return bad("its times cannot be read", "/sealddPol/tempPol");
        }
    }
    const auto sets = policy.value("bdwCtrlSets", std::vector<std::string>{});
    for (const auto& one : sets) {
        if (!one.starts_with("NOT_") && std::ranges::find(sets, "NOT_" + one) != sets.end()) {
            return bad("it says yes and no to " + one, "/sealddPol/bdwCtrlSets");
        }
    }
    return std::nullopt;
}

tl::expected<std::string, Refusal>
Policies::add(const Services& services, const std::string& caller, json content) {
    if (auto wrong = check(services, caller, content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    auto id = kept_.add({{"owner", caller}, {"content", std::move(content)}});
    if (!id) {
        return tl::make_unexpected(
            Refusal{.status = 503, .why = "there are too many policies", .where = ""});
    }
    return *std::move(id);
}

tl::expected<json, Refusal> Policies::get(const std::string& caller, const std::string& id) const {
    const auto kept = kept_.get(id);
    if (!kept || kept->at("owner") != caller) {
        return tl::make_unexpected(none());
    }
    return kept->at("content");
}

tl::expected<void, Refusal> Policies::replace(const Services& services,
                                              const std::string& caller,
                                              const std::string& id,
                                              json content) {
    if (const auto kept = get(caller, id); !kept) {
        return tl::make_unexpected(kept.error());
    }
    if (auto wrong = check(services, caller, content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    if (!kept_.replace(id, {{"owner", caller}, {"content", std::move(content)}})) {
        return tl::make_unexpected(none());
    }
    return {};
}

tl::expected<void, Refusal> Policies::remove(const std::string& caller, const std::string& id) {
    if (const auto kept = get(caller, id); !kept) {
        return tl::make_unexpected(kept.error());
    }
    kept_.remove(id);
    return {};
}

std::vector<json> Policies::configs_of(const std::string& service, const User& user) const {
    std::vector<json> out;
    for (const auto& [id, kept] : kept_.all()) {
        const auto& content = kept.at("content");
        const auto ids = content.at("appTrafficIds").get<std::vector<std::string>>();
        if (std::ranges::find(ids, service) != ids.end() &&
            (!content.contains("valTargetId") || user.is(content.at("valTargetId")))) {
            out.push_back(content);
        }
    }
    return out;
}

Policies::Together
Policies::of(const std::string& service, const User& user, Clock::time_point now) const {
    Together out;
    bool never_up = false;
    bool never_down = false;
    for (const auto& config : configs_of(service, user)) {
        const auto& policy = config.at("sealddPol");
        if (policy.contains("tempPol")) {
            out.is_time = out.is_time && is_time(policy.at("tempPol"), now).value_or(false);
        }
        for (const auto& one : policy.value("bdwCtrlSets", std::vector<std::string>{})) {
            out.share_up = out.share_up || one == "REALLOCATE_UL";
            out.share_down = out.share_down || one == "REALLOCATE_DL";
            never_up = never_up || one == "NOT_REALLOCATE_UL";
            never_down = never_down || one == "NOT_REALLOCATE_DL";
        }
        if (policy.contains("qualGuarPol")) {
            out.guarantees.push_back(policy.at("qualGuarPol").at("thresholds"));
        }
    }
    out.share_up = out.share_up && !never_up;
    out.share_down = out.share_down && !never_down;
    return out;
}

bool share_bandwidth(std::uint64_t total, std::vector<Share>& all, bool move) {
    if (all.empty()) {
        return true;
    }
    auto& last = all.back();
    if (total == 0) {
        last.now = last.most;
        return true;
    }
    const auto most = [&](const Share& one) { return one.most == 0 ? total : one.most; };
    if (!move) {
        const auto used = std::accumulate(
            all.begin(), all.end() - 1, std::uint64_t{0}, [](std::uint64_t sum, const Share& one) {
                return sum + one.now;
            });
        const auto left = used < total ? total - used : 0;
        last.now = std::min(most(last), left);
        return last.now > 0 && left >= last.least;
    }
    std::uint64_t needed = 0;
    for (const auto& one : all) {
        needed += one.least;
    }
    if (needed > total) {
        return false;
    }
    auto left = total - needed;
    std::vector<std::uint64_t> parts(all.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        parts[i] = all[i].least;
    }
    for (bool any = true; any && left > 0;) { // who has all it may takes no more
        const auto hungry = static_cast<std::uint64_t>(std::count_if(
            all.begin(), all.end(), [&, i = std::size_t{0}](const Share& one) mutable {
                return parts[i++] < most(one);
            }));
        any = hungry > 0;
        const auto each = any ? std::max<std::uint64_t>(left / hungry, 1) : 0;
        for (std::size_t i = 0; i < all.size() && left > 0; ++i) {
            if (parts[i] < most(all[i])) {
                const auto more = std::min({each, left, most(all[i]) - parts[i]});
                parts[i] += more;
                left -= more;
            }
        }
    }
    if (std::ranges::find(parts, std::uint64_t{0}) != parts.end()) {
        return false; // 0 would be no limit
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i].now = parts[i];
    }
    return true;
}

} // namespace sealdd
