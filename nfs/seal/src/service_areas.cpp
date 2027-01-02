#include "service_areas.hpp"

#include <algorithm>
#include <utility>

#include "places.hpp"

namespace seal {

using nlohmann::json;

namespace {

Refusal not_allowed() {
    return {.status = 403, .why = "the caller acts for no service", .where = ""};
}
Refusal none_known() {
    return {.status = 404, .why = "the caller has none of these areas", .where = ""};
}

} // namespace

ServiceAreas::ServiceAreas(nf_config::StateMap& areas,
                           std::size_t most,
                           nf_config::StateMap& subscriptions,
                           Mailbox::Settings settings,
                           Mailbox::Deliver deliver)
    : state_(areas), most_(most),
      mailbox_(
          subscriptions, settings, std::move(deliver), [](const std::string&, const json& news) {
              return json{{"valSvcAreaConts", news}};
          }) {
    for (const auto& [id, kept] : state_.load()) {
        const auto one = json::parse(kept);
        areas_[id] = {.owner = one.at("owner").get<std::string>(), .area = one.at("area")};
    }
}

tl::expected<json, Refusal>
ServiceAreas::put(const Caller& caller, const json& areas, bool may_be_new) {
    if (!caller.is_application) {
        return tl::make_unexpected(not_allowed());
    }
    for (std::size_t i = 0; i < areas.size(); ++i) {
        const auto& locations = areas.at(i).at("locations");
        const auto where = "/valSvcAreas/" + std::to_string(i) + "/locations";
        if (locations.empty() || areas.at(i).at("valSvcAreaId") == "") {
            return tl::make_unexpected(
                Refusal{.status = 400, .why = "an area has a name and a place", .where = where});
        }
        for (const auto& location : locations) {
            // Table 7.1.3.4.2.2-1: nwAreaInfo "shall not be present".
            const auto why = location.contains("nwAreaInfo")
                                 ? std::optional<std::string>("cells are no service area")
                                 : unusable_area(location);
            if (why.has_value()) {
                return tl::make_unexpected(Refusal{.status = 400, .why = *why, .where = where});
            }
        }
    }
    json done = json::array();
    json changed = json::array();
    {
        const std::lock_guard lock(mutex_);
        for (const auto& area : areas) {
            const auto id = area.at("valSvcAreaId").get<std::string>();
            const auto known = areas_.find(id);
            if (known == areas_.end() ? !may_be_new : known->second.owner != caller.id) {
                continue;
            }
            if (known == areas_.end() && areas_.size() >= most_) {
                if (done.empty()) {
                    return tl::make_unexpected(
                        Refusal{.status = 500, .why = "too many service areas", .where = ""});
                }
                continue;
            }
            if (known != areas_.end() && known->second.area != area) {
                changed.push_back(area);
            }
            state_.put(id, json{{"owner", caller.id}, {"area", area}}.dump());
            areas_[id] = {.owner = caller.id, .area = area};
            done.push_back(id);
        }
    }
    if (done.empty()) {
        return tl::make_unexpected(
            may_be_new ? Refusal{.status = 403, .why = "the IDs are another server's", .where = ""}
                       : none_known());
    }
    tell("UPDATE", changed);
    return done;
}

tl::expected<json, Refusal> ServiceAreas::configure(const Caller& caller, const json& areas) {
    return put(caller, areas, true);
}
tl::expected<json, Refusal> ServiceAreas::update(const Caller& caller, const json& areas) {
    return put(caller, areas, false);
}

tl::expected<json, Refusal> ServiceAreas::remove(const Caller& caller, const json& areas) {
    json done = json::array();
    json gone = json::array();
    {
        const std::lock_guard lock(mutex_);
        for (const auto& area : areas) {
            const auto id = area.at("valSvcAreaId").get<std::string>();
            const auto known = areas_.find(id);
            if (known == areas_.end() || known->second.owner != caller.id) {
                continue;
            }
            gone.push_back(std::move(known->second.area));
            areas_.erase(known);
            state_.remove(id);
            done.push_back(id);
        }
    }
    if (done.empty()) {
        return tl::make_unexpected(none_known());
    }
    tell("DELETE", gone);
    return done;
}

tl::expected<json, Refusal> ServiceAreas::list(const Caller& caller,
                                               const std::set<std::string>& ids) const {
    if (!caller.is_application && !caller.is_seal) {
        return tl::make_unexpected(not_allowed());
    }
    json out = json::array();
    const std::lock_guard lock(mutex_);
    for (const auto& [id, kept] : areas_) {
        if ((caller.is_seal || kept.owner == caller.id) && (ids.empty() || ids.contains(id))) {
            out.push_back(kept.area);
        }
    }
    return out;
}

std::optional<json> ServiceAreas::find(const std::string& caller, const std::string& id) const {
    const std::lock_guard lock(mutex_);
    const auto known = areas_.find(id);
    return known == areas_.end() || known->second.owner != caller
               ? std::nullopt
               : std::optional(known->second.area.at("locations"));
}

tl::expected<Mailbox::Subscription, Refusal> ServiceAreas::checked(const Caller& caller,
                                                                   json content) const {
    std::set<std::string> ids;
    for (std::size_t i = 0; i < content.at("events").size(); ++i) {
        const auto& event = content.at("events").at(i);
        if (event.at("event") != "UPDATE" && event.at("event") != "DELETE") {
            return tl::make_unexpected(Refusal{.status = 400,
                                               .why = "it is UPDATE or DELETE",
                                               .where = "/events/" + std::to_string(i) + "/event"});
        }
        ids.merge(event.at("valSvcAreaIds").get<std::set<std::string>>());
    }
    const auto known = list(caller, ids);
    if (!known.has_value()) {
        return tl::make_unexpected(known.error());
    }
    if (ids.empty() || known->size() != ids.size()) {
        return tl::make_unexpected(
            Refusal{.status = 404, .why = "not each of these areas is there", .where = ""});
    }
    const auto now = Clock::now();
    const auto until = mailbox_.end_of(
        content.contains("subscDur")
            ? std::optional(now + std::chrono::seconds(content.at("subscDur").get<int>()))
            : std::nullopt);
    content["subscDur"] = std::chrono::duration_cast<std::chrono::seconds>(until - now).count();
    if (content.contains("suppFeat")) {
        content["suppFeat"] = "0"; // table 7.1.3.6-1 has none
    }
    const auto uri = content.at("notifUri").get<std::string>();
    return Mailbox::Subscription{
        .owner = caller.id, .uri = uri, .content = std::move(content), .until = until};
}

tl::expected<std::string, Refusal> ServiceAreas::subscribe(const Caller& caller, json& content) {
    const auto wanted = checked(caller, content);
    if (!wanted.has_value()) {
        return tl::make_unexpected(wanted.error());
    }
    content = wanted->content;
    return mailbox_.add(*wanted);
}

tl::expected<json, Refusal> ServiceAreas::subscription(const Caller& caller,
                                                       const std::string& id) const {
    return mailbox_.content(caller.id, id);
}

tl::expected<json, Refusal>
ServiceAreas::replace(const Caller& caller, const std::string& id, json content) {
    if (const auto before = mailbox_.content(caller.id, id); !before.has_value()) {
        return before;
    }
    const auto wanted = checked(caller, std::move(content));
    if (!wanted.has_value()) {
        return tl::make_unexpected(wanted.error());
    }
    return mailbox_.replace(id, *wanted).map([&] { return wanted->content; });
}

tl::expected<json, Refusal>
ServiceAreas::change(const Caller& caller, const std::string& id, const json& patch) {
    auto content = mailbox_.content(caller.id, id);
    if (!content.has_value()) {
        return content;
    }
    content->update(patch);
    return replace(caller, id, *std::move(content));
}

tl::expected<void, Refusal> ServiceAreas::unsubscribe(const Caller& caller, const std::string& id) {
    return mailbox_.end(caller.id, id);
}

void ServiceAreas::tell(const char* event, const json& areas) {
    if (areas.empty()) {
        return;
    }
    mailbox_.tell([&](const Mailbox::Reader& reader) {
        json told = json::array();
        for (const auto& wanted : reader.content.at("events")) {
            if (wanted.at("event") != event) {
                continue;
            }
            const auto& ids = wanted.at("valSvcAreaIds");
            for (const auto& area : areas) {
                if (const auto& id = area.at("valSvcAreaId");
                    std::ranges::find(ids, id) != ids.end()) {
                    told.push_back(std::string(event) == "UPDATE"
                                       ? json{{"event", event}, {"valSvcAreas", {area}}}
                                       : json{{"event", event}, {"valSvcAreaIds", {id}}});
                }
            }
        }
        return told;
    });
}

} // namespace seal
