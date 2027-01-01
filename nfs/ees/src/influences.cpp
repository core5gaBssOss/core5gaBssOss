#include "influences.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace ees {

using nlohmann::json;

namespace {

bool has(const json& list, const json& one) {
    return std::find(list.begin(), list.end(), one) != list.end();
}

// Each once, and only what the NEF's API can name.
tl::expected<json, std::string> targets(const json& request, const char* name) {
    auto out = json::array();
    for (const auto& target : request.value(name, json::array())) {
        const auto at = [&](const char* what) { return std::string(name) + ": " + what; };
        if (target.size() != 1) {
            return tl::make_unexpected(at("exactly one identifier for each phone or group"));
        }
        if (target.contains("edgeUeId")) { // NOTE 1 and 2
            return tl::make_unexpected(at("edgeUeId is not for this service"));
        }
        if (target.contains("intGrpId")) {
            return tl::make_unexpected(at("intGrpId is not supported, only extGrpId"));
        }
        if (const auto ip = target.find("ueIpAddr");
            ip != target.end() &&
            (ip->size() != 1 || !(ip->contains("ipv4Addr") || ip->contains("ipv6Addr")))) {
            return tl::make_unexpected(at("ueIpAddr has to be one ipv4Addr or ipv6Addr"));
        }
        if (!has(out, target)) {
            out.push_back(target);
        }
    }
    return out;
}

// What the core is asked for: an empty target is all phones.
json wanted_at_core(const json& content) {
    return content.value("anyUe", false) ? json::array({json::object()}) : content.at("tgtUes");
}

} // namespace

tl::expected<json, std::string> influence_after(const std::optional<json>& before,
                                                const json& request) {
    const json who = before.has_value() ? before->at("requestorId") : request.at("requestorId");
    const bool all = request.value("anyUe", false);
    const bool whole = request.contains("tgtUes");
    const bool part = request.contains("addTgtUes") || request.contains("deleTgtUes");
    if (int{all} + int{whole} + int{part} > 1) {
        return tl::make_unexpected(
            std::string("only one of anyUe, tgtUes, and addTgtUes with deleTgtUes"));
    }
    if (all) {
        return json{{"requestorId", who}, {"anyUe", true}};
    }
    if (part && !before.has_value()) {
        return tl::make_unexpected(std::string("addTgtUes and deleTgtUes are for an update"));
    }
    if (!whole && !part) {
        return tl::make_unexpected(std::string("no phone is named"));
    }
    json out{{"requestorId", who}, {"tgtUes", json::array()}};
    auto& phones = out["tgtUes"];
    if (whole) {
        auto named = targets(request, "tgtUes");
        if (!named.has_value()) {
            return named;
        }
        phones = std::move(*named);
    } else {
        const auto come = targets(request, "addTgtUes");
        const auto go = targets(request, "deleTgtUes");
        if (!come.has_value() || !go.has_value()) {
            return come.has_value() ? go : come;
        }
        for (const auto& phone : before->value("tgtUes", json::array())) {
            if (!has(*go, phone)) {
                phones.push_back(phone);
            }
        }
        for (const auto& phone : *come) {
            if (has(*go, phone)) {
                return tl::make_unexpected(std::string("a phone is in addTgtUes and deleTgtUes"));
            }
            if (!has(phones, phone)) {
                phones.push_back(phone);
            }
        }
    }
    if (phones.empty()) {
        return tl::make_unexpected(std::string("no phone is left: DELETE ends the influence"));
    }
    return out;
}

tl::expected<json, std::string> influence_traffic(const json& profile) {
    const auto& at = profile.at("endPt");
    auto flows = json::array();
    for (const char* kind : {"ipv4Addrs", "ipv6Addrs"}) {
        for (const auto& address : at.value(kind, json::array())) {
            flows.push_back("permit out ip from " + address.get<std::string>() + " to assigned");
        }
    }
    if (flows.empty()) {
        return tl::make_unexpected(
            std::string("the server is not registered with its IP address, by which the core "
                        "knows its traffic"));
    }
    const auto routes = profile.value("appLocs", json::array());
    if (routes.empty()) {
        return tl::make_unexpected(
            std::string("the server is not registered with appLocs, the way to it"));
    }
    json filters = json::array();
    for (const auto& flow : flows) {
        filters.push_back({{"flowId", filters.size() + 1}, {"flowDescriptions", {flow}}});
    }
    return json{{"trafficFilters", std::move(filters)}, {"trafficRoutes", routes}};
}

json influence_for_core(const json& traffic, const json& target) {
    auto out = traffic;
    if (target.empty()) {
        out["anyUeInd"] = true;
    } else if (target.contains("gpsi")) {
        out["gpsi"] = target.at("gpsi");
    } else if (target.contains("extGrpId")) {
        out["externalGroupId"] = target.at("extGrpId");
    } else {
        out.update(target.at("ueIpAddr")); // ipv4Addr or ipv6Addr in both
    }
    return out;
}

tl::expected<std::string, Refusal>
Influences::add(const std::string& owner, const json& content, const json& traffic) {
    if (!nef_.there()) {
        return tl::make_unexpected(Refusal{.status = 403, .cause = ""});
    }
    auto core = json::array();
    const auto take_back = [&] {
        for (const auto& one : core) {
            if (!nef_.ask("DELETE", one.at("uri").get<std::string>(), "").has_value()) {
                spdlog::error("ees: {} stays at the NEF, and nobody asked for it",
                              one.at("uri").get<std::string>());
            }
        }
    };
    for (const auto& target : wanted_at_core(content)) {
        const auto uri = nef_.subscribe(influence_for_core(traffic, target).dump());
        if (!uri.has_value()) {
            take_back();
            return tl::make_unexpected(uri.error());
        }
        core.push_back({{"target", target}, {"uri", *uri}});
    }
    const auto id = kept_.add({{"owner", owner},
                               {"content", content},
                               {"traffic", traffic},
                               {"core", core},
                               {"leaving", json::array()}});
    if (!id.has_value()) {
        take_back();
        return tl::make_unexpected(Refusal{.status = 500, .cause = "INSUFFICIENT_RESOURCES"});
    }
    return *id;
}

Influences::Changed
Influences::change(const std::string& id, const json& request, std::size_t most) {
    const std::lock_guard lock(lock_of(id));
    Changed out;
    auto stored = kept_.get(id);
    if (!stored.has_value()) {
        out.refused = Refusal{.status = 404, .cause = ""};
        return out;
    }
    auto after =
        influence_after(std::optional<json>(std::in_place, stored->at("content")), request);
    if (!after.has_value()) {
        out.wrong = after.error();
        return out;
    }
    const auto wanted = wanted_at_core(*after);
    if (wanted.size() > most) {
        out.wrong = "more than " + std::to_string(most) + " phones and groups";
        return out;
    }
    // First what comes: if the core refuses it, everything stays as it was.
    auto core = json::array();
    auto leaving = stored->at("leaving");
    auto had = json::array();
    for (const auto& one : stored->at("core")) {
        if (has(wanted, one.at("target"))) {
            core.push_back(one);
            had.push_back(one.at("target"));
        } else {
            leaving.push_back(one.at("uri"));
        }
    }
    auto added = json::array();
    for (const auto& target : wanted) {
        if (has(had, target)) {
            continue;
        }
        const auto uri = nef_.subscribe(influence_for_core(stored->at("traffic"), target).dump());
        if (!uri.has_value()) {
            out.refused = uri.error();
            break;
        }
        added.push_back(*uri);
        core.push_back({{"target", target}, {"uri", *uri}});
    }
    if (out.refused.has_value()) {
        leaving = stored->at("leaving");
        leaving.insert(leaving.end(), added.begin(), added.end());
    } else {
        (*stored)["content"] = *after;
        (*stored)["core"] = core;
        out.content = std::move(*after);
    }
    // What the core does not take away now, refresh() tries again.
    std::erase_if(leaving.get_ref<json::array_t&>(), [&](const json& uri) {
        return nef_.ask("DELETE", uri.get<std::string>(), "").has_value();
    });
    (*stored)["leaving"] = leaving;
    kept_.replace(id, std::move(*stored));
    return out;
}

std::optional<Refusal> Influences::end(const std::string& id) {
    const std::lock_guard lock(lock_of(id));
    auto stored = kept_.get(id);
    if (!stored.has_value()) {
        return Refusal{.status = 404, .cause = ""};
    }
    auto uris = stored->at("leaving");
    for (const auto& one : stored->at("core")) {
        uris.push_back(one.at("uri"));
    }
    for (const auto& uri : uris) {
        // A rule that is left behind would go on leading traffic to a server that is not there.
        if (const auto gone = nef_.ask("DELETE", uri.get<std::string>(), ""); !gone.has_value()) {
            return gone.error(); // it stays here, so that it can be ended again
        }
    }
    kept_.remove(id);
    return std::nullopt;
}

std::optional<Refusal> Influences::refresh(const std::string& id, const json& traffic) {
    const std::lock_guard lock(lock_of(id));
    auto stored = kept_.get(id);
    if (!stored.has_value() ||
        (stored->at("traffic") == traffic && stored->at("leaving").empty())) {
        return std::nullopt;
    }
    std::optional<Refusal> out;
    if (stored->at("traffic") != traffic) {
        for (auto& one : (*stored)["core"]) {
            const auto body = influence_for_core(traffic, one.at("target")).dump();
            const auto moved = nef_.ask("PUT", one.at("uri").get<std::string>(), body);
            if (!moved.has_value()) {
                out = moved.error();
                break;
            }
        }
        if (!out.has_value()) {
            (*stored)["traffic"] = traffic;
        }
    }
    std::erase_if((*stored)["leaving"].get_ref<json::array_t&>(), [&](const json& uri) {
        const auto gone = nef_.ask("DELETE", uri.get<std::string>(), "");
        if (!gone.has_value()) {
            out = gone.error();
        }
        return gone.has_value();
    });
    kept_.replace(id, std::move(*stored));
    return out;
}

} // namespace ees
