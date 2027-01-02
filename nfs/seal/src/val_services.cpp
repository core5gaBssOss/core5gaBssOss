#include "val_services.hpp"

#include <algorithm>
#include <map>
#include <utility>

namespace seal {

using nlohmann::json;

bool ValUser::is(const json& target) const {
    if (target.contains("valUserId")) {
        return !user_id.empty() && target.at("valUserId") == user_id;
    }
    return !ue_id.empty() && target.value("valUeId", "") == ue_id;
}

json ValUser::target() const {
    return user_id.empty() ? json{{"valUeId", ue_id}} : json{{"valUserId", user_id}};
}

const ValUser* ValService::find(const json& target) const {
    const auto found =
        std::ranges::find_if(users, [&](const ValUser& user) { return user.is(target); });
    return found == users.end() ? nullptr : &*found;
}

tl::expected<ValServices, std::string> parse_val_services(const json& setting) {
    ValServices out;
    const auto bad = [](const std::string& why) { return tl::make_unexpected(why); };
    try {
        for (const auto& entry : setting) {
            ValService service{.id = entry.at("id").get<std::string>(),
                               .servers = entry.at("servers").get<std::set<std::string>>(),
                               .users = {},
                               .follow_places = entry.value("follow_places", false),
                               .lan = std::nullopt};
            if (service.id.empty() || find_service(out, service.id) != nullptr) {
                return bad("each service needs an id of its own");
            }
            if (service.servers.contains("")) {
                return bad(service.id + ": a server without a name");
            }
            std::set<std::pair<char, std::string>> ids;
            for (const auto& one : entry.value("users", json::array())) {
                ValUser user{.user_id = one.value("val_user_id", ""),
                             .ue_id = one.value("val_ue_id", ""),
                             .gpsi = one.value("gpsi", ""),
                             .profile = one.value("profile", ""),
                             .service_information = one.value("service_information", "")};
                if (user.user_id.empty() && user.ue_id.empty()) {
                    return bad(service.id + ": a user without val_user_id and val_ue_id");
                }
                if ((!user.user_id.empty() && !ids.emplace('u', user.user_id).second) ||
                    (!user.ue_id.empty() && !ids.emplace('e', user.ue_id).second)) {
                    return bad(service.id + ": two users with one ID");
                }
                service.users.push_back(std::move(user));
            }
            if (const auto lan = entry.find("lan"); lan != entry.end()) {
                json snssai{{"sst", lan->at("sst").get<int>()}};
                if (const auto sd = lan->value("sd", ""); !sd.empty()) {
                    snssai["sd"] = sd;
                }
                service.lan = Lan{.dnn = lan->at("dnn").get<std::string>(),
                                  .snssai = std::move(snssai),
                                  .os_id = lan->at("os_id").get<std::string>(),
                                  .app_ids = lan->at("app_ids").get<std::vector<std::string>>()};
                if (service.lan->dnn.empty() || service.lan->app_ids.empty()) {
                    return bad(service.id + ": lan needs a dnn and app_ids");
                }
            }
            out.push_back(std::move(service));
        }
    } catch (const json::exception& e) {
        return bad(e.what());
    }
    return out;
}

const ValService* find_service(const ValServices& services, const std::string& id) {
    const auto found = std::ranges::find(services, id, &ValService::id);
    return found == services.end() ? nullptr : &*found;
}

std::set<std::string> services_of(const ValServices& services, const std::string& caller) {
    std::set<std::string> out;
    for (const auto& service : services) {
        if (service.servers.contains(caller)) {
            out.insert(service.id);
        }
    }
    return out;
}

json profiles(const ValServices& services, const std::set<std::string>& of, const json& target) {
    json out = json::array();
    for (const auto& service : services) {
        const auto* user = of.contains(service.id) ? service.find(target) : nullptr;
        if (user != nullptr && !user->profile.empty()) {
            out.push_back({{"profileInformation", user->profile}, {"valTgtUe", target}});
        }
    }
    return out;
}

json service_data(const ValServices& services,
                  const std::set<std::string>& ues,
                  const std::set<std::string>& users,
                  const std::set<std::string>& ids) {
    std::map<std::pair<json, std::string>, json> found; // by user and information: services
    for (const auto& service : services) {
        if (!ids.empty() && !ids.contains(service.id)) {
            continue;
        }
        for (const auto& user : service.users) {
            json target;
            if (ues.empty() && users.empty()) {
                target = user.target();
            } else if (users.contains(user.user_id)) {
                target = {{"valUserId", user.user_id}};
            } else if (ues.contains(user.ue_id)) {
                target = {{"valUeId", user.ue_id}};
            } else {
                continue;
            }
            found[{target, user.service_information}].push_back(service.id);
        }
    }
    json out = json::array();
    for (const auto& [who, in] : found) {
        json one{{"valTgtUe", who.first}, {"valServIds", in}};
        if (!who.second.empty()) {
            one["valServSpecInfo"] = who.second;
        }
        out.push_back(std::move(one));
    }
    return out;
}

} // namespace seal
