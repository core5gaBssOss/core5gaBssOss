#include "groups.hpp"

#include "sbi_core/uuid.hpp"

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

Groups::Groups(nf_config::StateMap& state, std::size_t most, LanGroups* lan, std::string domain)
    : groups_(state, most), lan_(lan), domain_(std::move(domain)) {}

Groups::Kept Groups::kept(const json& stored) {
    return {.document = stored.at("document"),
            .uri = stored.value("uri", ""),
            .params = stored.value("params", json())};
}

json Groups::stored(const Kept& group) {
    return group.uri.empty()
               ? json{{"document", group.document}}
               : json{{"document", group.document}, {"uri", group.uri}, {"params", group.params}};
}

tl::expected<json, Refusal> Groups::lan_params(const ValServices& services, const json& document) {
    const auto bad = [](const std::string& why, const std::string& where) {
        return tl::make_unexpected(Refusal{.status = 400, .why = why, .where = where});
    };
    const auto& type = document.at("com5GLanType");
    if (type == "UNSTRUCTURED") { // table 7.2.1.4.2.2-1, NOTE 2
        return bad("a 5G LAN group is IP or Ethernet", "/com5GLanType");
    }
    json params{{"exterGroupId", document.at("extGrpId")}, {"sessionType", type}};
    json gpsis = json::object();
    json applications = json::object();
    const Lan* lan = nullptr;
    std::vector<const ValService*> its;
    for (const auto& id : services_in(document)) {
        const auto* service = find_service(services, id);
        if (!service->lan || (lan != nullptr && (lan->dnn != service->lan->dnn ||
                                                 lan->snssai != service->lan->snssai))) {
            return bad("the services of the group have no 5G LAN in common", "/com5GLanType");
        }
        lan = &*service->lan;
        its.push_back(service);
        auto& system = applications[lan->os_id];
        system["osId"] = lan->os_id;
        for (const auto& application : lan->app_ids) {
            system["appIds"][application] = application;
        }
    }
    const auto members = document.value("members", json::array());
    for (std::size_t i = 0; i < members.size(); ++i) {
        std::string gpsi;
        for (const auto* service : its) {
            const auto* user = service->find(members.at(i));
            gpsi = user != nullptr && gpsi.empty() ? user->gpsi : gpsi;
        }
        if (gpsi.empty()) {
            return bad("the 5G identity of the member is not known",
                       "/members/" + std::to_string(i));
        }
        gpsis[gpsi] = gpsi;
    }
    if (gpsis.empty()) {
        return bad("a 5G LAN group needs members", "/members");
    }
    params["dnn"] = lan->dnn;
    params["snssai"] = lan->snssai;
    params["gpsis"] = std::move(gpsis);
    params["appDesps"] = std::move(applications);
    return params;
}

tl::expected<Groups::Kept, Refusal>
Groups::at_nef(const ValServices& services, const Kept& before, json document) {
    const bool was = !before.uri.empty();
    if (!document.contains("com5GLanType")) {
        if (was) {
            if (auto gone = lan_->remove(before.uri, before.params); !gone.has_value()) {
                return tl::make_unexpected(gone.error());
            }
        }
        return Kept{.document = std::move(document), .uri = "", .params = {}};
    }
    if (lan_ == nullptr) {
        return tl::make_unexpected(Refusal{.status = 400,
                                           .why = "5G LAN-type communication is not offered",
                                           .where = "/com5GLanType"});
    }
    if (!document.contains("extGrpId")) {
        document["extGrpId"] = was ? before.document.at("extGrpId")
                                   : json(sbi_core::generate_uuid_v4() + "@" + domain_);
    }
    for (const char* fixed : {"com5GLanType", "extGrpId"}) { // TS 29.522 4.4.15.3
        if (was && before.document.at(fixed) != document.at(fixed)) {
            return tl::make_unexpected(Refusal{.status = 400,
                                               .why = "it cannot be changed in a 5G LAN group",
                                               .where = std::string("/") + fixed});
        }
    }
    auto params = lan_params(services, document);
    if (!params.has_value()) {
        return tl::make_unexpected(params.error());
    }
    auto uri = was ? lan_->change(before.uri, *params) : lan_->create(*params);
    if (!uri.has_value()) {
        return tl::make_unexpected(uri.error());
    }
    return Kept{
        .document = std::move(document), .uri = *std::move(uri), .params = *std::move(params)};
}

tl::expected<json, Refusal>
Groups::put(const ValServices& services, const std::string& id, const Kept& before, json document) {
    auto group = at_nef(services, before, std::move(document));
    if (!group.has_value()) {
        return tl::make_unexpected(group.error());
    }
    if (!groups_.replace(id, stored(*group))) {
        return tl::make_unexpected(unknown_group());
    }
    told_(services, before.document, group->document);
    return std::move(group->document);
}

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
        const auto& its_document = other.at("document");
        if (id != own_id && its_document.at("valGroupId") == document.at("valGroupId") &&
            share(services_in(its_document), its)) {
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
    auto group = at_nef(services, {}, std::move(document));
    if (!group.has_value()) {
        return tl::make_unexpected(group.error());
    }
    const auto id = groups_.add(stored(*group));
    if (!id.has_value()) {
        if (!group->uri.empty()) {
            (void)lan_->remove(group->uri, group->params);
        }
        return tl::make_unexpected(Refusal{.status = 500, .why = "too many groups", .where = ""});
    }
    told_(services, json(), group->document);
    return Created{.id = *id, .document = std::move(group->document)};
}

tl::expected<json, Refusal>
Groups::read(const ValServices& services, const std::string& caller, const std::string& id) const {
    const auto group = groups_.get(id);
    if (!group.has_value()) {
        return tl::make_unexpected(unknown_group());
    }
    auto document = kept(*group).document;
    if (!share(services_of(services, caller), services_in(document))) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "the caller acts for no service of it", .where = ""});
    }
    return document;
}

tl::expected<Groups::Kept, Refusal>
Groups::mine(const ValServices& services, const std::string& caller, const std::string& id) const {
    if (const auto seen = read(services, caller, id); !seen.has_value()) {
        return tl::make_unexpected(seen.error());
    }
    const auto group = groups_.get(id);
    if (!group.has_value()) {
        return tl::make_unexpected(unknown_group());
    }
    auto out = kept(*group);
    if (!std::ranges::includes(services_of(services, caller), services_in(out.document))) {
        return tl::make_unexpected(Refusal{
            .status = 403, .why = "the caller does not act for all services of it", .where = ""});
    }
    return out;
}

tl::expected<json, Refusal> Groups::replace(const ValServices& services,
                                            const std::string& caller,
                                            const std::string& id,
                                            json document) {
    const std::lock_guard lock(changing_);
    const auto before = mine(services, caller, id);
    if (!before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    if (document.at("valGroupId") != before->document.at("valGroupId")) {
        return tl::make_unexpected(
            Refusal{.status = 400, .why = "a group keeps its ID", .where = "/valGroupId"});
    }
    if (auto refusal = refused(services, caller, document, id)) {
        return tl::make_unexpected(std::move(*refusal));
    }
    return put(services, id, *before, std::move(document));
}

tl::expected<json, Refusal> Groups::change(const ValServices& services,
                                           const std::string& caller,
                                           const std::string& id,
                                           const json& patch) {
    const std::lock_guard lock(changing_);
    const auto before = mine(services, caller, id);
    if (!before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    auto document = before->document;
    document.merge_patch(patch);
    if (auto refusal = refused(services, caller, document, id)) {
        return tl::make_unexpected(std::move(*refusal));
    }
    return put(services, id, *before, std::move(document));
}

tl::expected<void, Refusal>
Groups::remove(const ValServices& services, const std::string& caller, const std::string& id) {
    const std::lock_guard lock(changing_);
    const auto group = mine(services, caller, id);
    if (!group.has_value()) {
        return tl::make_unexpected(group.error());
    }
    if (!group->uri.empty()) {
        if (auto gone = lan_->remove(group->uri, group->params); !gone.has_value()) {
            return gone;
        }
    }
    if (!groups_.remove(id)) {
        return tl::make_unexpected(unknown_group());
    }
    told_(services, group->document, json());
    return {};
}

std::map<std::string, json> Groups::list(const ValServices& services,
                                         const std::string& caller,
                                         const std::string& group_id,
                                         const std::string& service_id) const {
    const auto may = services_of(services, caller);
    std::map<std::string, json> out;
    for (const auto& [id, group] : groups_.all()) {
        auto document = kept(group).document;
        const auto its = services_in(document);
        if (share(may, its) && (group_id.empty() || document.at("valGroupId") == group_id) &&
            (service_id.empty() || its.contains(service_id))) {
            out.emplace(id, std::move(document));
        }
    }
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
