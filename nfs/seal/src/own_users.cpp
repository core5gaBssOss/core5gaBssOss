#include "own_users.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace seal {

using nlohmann::json;

OwnUsers::OwnUsers(nf_config::StateMap& state, Limits limits)
    : limits_(limits), kept_(state, limits.most) {}

std::optional<Refusal>
OwnUsers::check(const ValServices& services, const std::string& caller, json& content) const {
    const auto mine = services_of(services, caller);
    std::size_t users = 0;
    for (const auto& service : content.at("valSvcConf")) {
        if (!mine.contains(service.at("valServiceId").get<std::string>())) {
            return Refusal{.status = 403,
                           .why =
                               "the caller does not act for " + service.at("valServiceId").dump(),
                           .where = ""};
        }
        users += service.at("idList").size();
        if (std::ranges::any_of(service.at("idList"), [](const json& target) {
                return target.value("valUserId", "").empty() && target.value("valUeId", "").empty();
            })) {
            return Refusal{
                .status = 400, .why = "a user without a name", .where = "/valSvcConf/idList"};
        }
    }
    if (users > limits_.most_users) {
        return Refusal{.status = 403, .why = "too many users in one configuration", .where = ""};
    }
    if (content.contains("suppFeat")) {
        content["suppFeat"] = "0"; // table 7.8.1.7-1 has none
    }
    return std::nullopt;
}

tl::expected<OwnUsers::Made, Refusal>
OwnUsers::create(const ValServices& services, const std::string& caller, json content) {
    if (auto wrong = check(services, caller, content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto id = kept_.add({{"owner", caller}, {"content", content}});
    if (!id.has_value()) {
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "too many configurations", .where = ""});
    }
    return Made{.id = *id, .content = std::move(content)};
}

tl::expected<json, Refusal> OwnUsers::read(const std::string& caller, const std::string& id) const {
    const auto kept = kept_.get(id);
    if (!kept.has_value()) {
        return tl::make_unexpected(
            Refusal{.status = 404, .why = "no such configuration", .where = ""});
    }
    if (kept->at("owner") != caller) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "it is another server's", .where = ""});
    }
    return kept->at("content");
}

json OwnUsers::list(const std::string& owner, const std::set<std::string>& ids) const {
    json out = json::array();
    for (const auto& [id, kept] : kept_.all()) {
        if (kept.at("owner") == owner && (ids.empty() || ids.contains(id))) {
            out.push_back(kept.at("content"));
        }
    }
    return out;
}

tl::expected<json, Refusal> OwnUsers::replace(const ValServices& services,
                                              const std::string& caller,
                                              const std::string& id,
                                              json content) {
    if (auto before = read(caller, id); !before.has_value()) {
        return before;
    }
    if (auto wrong = check(services, caller, content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    kept_.replace(id, {{"owner", caller}, {"content", content}});
    return content;
}

tl::expected<void, Refusal> OwnUsers::end(const std::string& caller, const std::string& id) {
    if (const auto before = read(caller, id); !before.has_value()) {
        return tl::make_unexpected(before.error());
    }
    kept_.remove(id);
    return {};
}

ValServices OwnUsers::with(ValServices services) const {
    for (const auto& [id, kept] : kept_.all()) {
        for (const auto& more : kept.at("content").at("valSvcConf")) {
            const auto service =
                std::ranges::find(services, more.at("valServiceId"), [](const ValService& one) {
                    return json(one.id);
                });
            if (service == services.end() ||
                !service->servers.contains(kept.at("owner").get<std::string>())) {
                continue;
            }
            for (const auto& target : more.at("idList")) {
                if (service->find(target) == nullptr) {
                    service->users.push_back({.user_id = target.value("valUserId", ""),
                                              .ue_id = target.value("valUeId", ""),
                                              .gpsi = "",
                                              .profile = "",
                                              .service_information = ""});
                }
            }
        }
    }
    return services;
}

} // namespace seal
