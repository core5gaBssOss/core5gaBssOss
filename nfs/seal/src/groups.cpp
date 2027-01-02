#include "groups.hpp"

#include <algorithm>
#include <utility>

namespace seal {

using nlohmann::json;

namespace {

std::set<std::string> services_in(const json& document) {
    return document.value("valServiceIds", std::set<std::string>{});
}
bool share(const std::set<std::string>& a, const std::set<std::string>& b) {
    return std::ranges::any_of(a, [&](const std::string& one) { return b.contains(one); });
}
// The features of TS 29.549 table 7.2.1.6-1 that both sides have: PatchUpdate, the first.
std::string common_features(const std::string& wanted) {
    if (wanted.empty()) {
        return "0";
    }
    const char last = wanted.back();
    const int digit = last <= '9' ? last - '0' : (last | 0x20) - 'a' + 10;
    return digit % 2 == 1 ? "1" : "0";
}
Refusal unknown_group() {
    return {.status = 404, .why = "no such group", .where = ""};
}

} // namespace

Groups::Groups(nf_config::StateMap& state, std::size_t most) : groups_(state, most) {}

std::optional<Refusal> Groups::refused(const ValServices& services,
                                       const std::string& caller,
                                       json& document,
                                       const std::string& own_id) const {
    const auto bad = [](const std::string& why, const std::string& where) {
        return Refusal{.status = 400, .why = why, .where = where};
    };
    const auto not_allowed = [](const std::string& why) {
        return Refusal{.status = 403, .why = why, .where = ""};
    };
    document.erase("resUri"); // "not modifiable by the VAL server"
    if (document.contains("suppFeat")) {
        document["suppFeat"] = common_features(document.at("suppFeat").get<std::string>());
    }
    const auto may = services_of(services, caller);
    if (may.empty()) {
        return not_allowed("the caller acts for no service");
    }
    if (document.at("valGroupId").get<std::string>().empty()) {
        return bad("the group needs an ID", "/valGroupId");
    }
    if (!document.contains("valGrpConf")) { // table 7.2.1.4.2.2-1: shall be in the request
        return bad("the configuration of the group is missing", "/valGrpConf");
    }
    if (!document.contains("valServiceIds")) {
        if (may.size() > 1) {
            return bad("the caller acts for more than one service: name those of the group",
                       "/valServiceIds");
        }
        document["valServiceIds"] = may;
    }
    const auto its = services_in(document);
    document["valServiceIds"] = its; // each once
    for (const auto& id : its) {
        if (!may.contains(id)) {
            return not_allowed("the caller does not act for the service " + id);
        }
    }
    for (const char* place : {"locInfo", "addLocInfo", "valSvcAreaId"}) {
        if (document.contains(place)) {
            return bad("groups by place are not offered", std::string("/") + place);
        }
    }
    if (document.contains("com5GLanType")) {
        return bad("5G LAN-type communication is not offered", "/com5GLanType");
    }
    // Only users of its services: else a server could gather strangers.
    std::set<json> members;
    const auto listed = document.value("members", json::array());
    for (std::size_t i = 0; i < listed.size(); ++i) {
        const auto where = "/members/" + std::to_string(i);
        const auto& member = listed.at(i);
        if (member.contains("valUserId") == member.contains("valUeId")) {
            return bad("a member is a user or a UE", where);
        }
        if (!members.insert(member).second) {
            return bad("a member is there twice", where);
        }
        if (std::ranges::none_of(its, [&](const std::string& id) {
                return find_service(services, id)->find(member) != nullptr;
            })) {
            return bad("the member is no user of a service of the group", where);
        }
    }
    for (const auto& [id, other] : groups_.all()) {
        if (id != own_id && other.at("valGroupId") == document.at("valGroupId") &&
            share(services_in(other), its)) {
            return not_allowed("a service of the group has another group with this ID");
        }
    }
    return std::nullopt;
}

tl::expected<Groups::Created, Refusal>
Groups::create(const ValServices& services, const std::string& caller, json document) {
    const std::lock_guard lock(changing_);
    if (auto refusal = refused(services, caller, document, "")) {
        return tl::make_unexpected(std::move(*refusal));
    }
    const auto id = groups_.add(document);
    if (!id.has_value()) {
        return tl::make_unexpected(Refusal{.status = 500, .why = "too many groups", .where = ""});
    }
    return Created{.id = *id, .document = std::move(document)};
}

tl::expected<json, Refusal>
Groups::read(const ValServices& services, const std::string& caller, const std::string& id) const {
    auto document = groups_.get(id);
    if (!document.has_value()) {
        return tl::make_unexpected(unknown_group());
    }
    if (!share(services_of(services, caller), services_in(*document))) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "the caller acts for no service of it", .where = ""});
    }
    return *std::move(document);
}

tl::expected<json, Refusal>
Groups::mine(const ValServices& services, const std::string& caller, const std::string& id) const {
    auto document = read(services, caller, id);
    if (document.has_value() &&
        !std::ranges::includes(services_of(services, caller), services_in(*document))) {
        return tl::make_unexpected(Refusal{
            .status = 403, .why = "the caller does not act for all services of it", .where = ""});
    }
    return document;
}

tl::expected<json, Refusal> Groups::replace(const ValServices& services,
                                            const std::string& caller,
                                            const std::string& id,
                                            json document) {
    const std::lock_guard lock(changing_);
    const auto before = mine(services, caller, id);
    if (!before.has_value()) {
        return before;
    }
    if (document.at("valGroupId") != before->at("valGroupId")) {
        return tl::make_unexpected(
            Refusal{.status = 400, .why = "a group keeps its ID", .where = "/valGroupId"});
    }
    if (auto refusal = refused(services, caller, document, id)) {
        return tl::make_unexpected(std::move(*refusal));
    }
    if (!groups_.replace(id, document)) {
        return tl::make_unexpected(unknown_group());
    }
    return document;
}

tl::expected<json, Refusal> Groups::change(const ValServices& services,
                                           const std::string& caller,
                                           const std::string& id,
                                           const json& patch) {
    const std::lock_guard lock(changing_);
    auto document = mine(services, caller, id);
    if (!document.has_value()) {
        return document;
    }
    document->merge_patch(patch);
    if (auto refusal = refused(services, caller, *document, id)) {
        return tl::make_unexpected(std::move(*refusal));
    }
    if (!groups_.replace(id, *document)) {
        return tl::make_unexpected(unknown_group());
    }
    return document;
}

tl::expected<void, Refusal>
Groups::remove(const ValServices& services, const std::string& caller, const std::string& id) {
    const std::lock_guard lock(changing_);
    if (const auto document = mine(services, caller, id); !document.has_value()) {
        return tl::make_unexpected(document.error());
    }
    if (!groups_.remove(id)) {
        return tl::make_unexpected(unknown_group());
    }
    return {};
}

std::map<std::string, json> Groups::list(const ValServices& services,
                                         const std::string& caller,
                                         const std::string& group_id,
                                         const std::string& service_id) const {
    const auto may = services_of(services, caller);
    auto out = groups_.all();
    std::erase_if(out, [&](const auto& entry) {
        const auto its = services_in(entry.second);
        return !share(may, its) ||
               (!group_id.empty() && entry.second.at("valGroupId") != group_id) ||
               (!service_id.empty() && !its.contains(service_id));
    });
    return out;
}

json selected(const json& document, bool with_members, bool with_configuration) {
    if (!with_members && !with_configuration) {
        return document;
    }
    json out{{"valGroupId", document.at("valGroupId")}};
    if (with_members && document.contains("members")) {
        out["members"] = document.at("members");
    }
    if (with_configuration) {
        out["valGrpConf"] = document.at("valGrpConf");
    }
    return out;
}

} // namespace seal
