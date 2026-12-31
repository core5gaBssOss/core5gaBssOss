#include "management.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <future>
#include <memory>

#include "TS29257_UAE_DAASupport.hpp"
#include "TS29257_UAE_NTZManagement.hpp"
#include "messages.hpp"
#include "nearby.hpp"
#include "ue_tracking/areas.hpp"

namespace uae {

using nlohmann::json;
using Api = Management::Api;

namespace {

std::string now() {
    return sbi_core::format_rfc3339(std::chrono::system_clock::now());
}

const json& body_of(const json& kept) {
    return kept.at("policy");
}

bool has(const json& kept, const std::string& gpsi) {
    const auto& all = kept.at("gpsis");
    return std::find(all.begin(), all.end(), json(gpsi)) != all.end();
}

json only(const std::string& gpsi) { // a UasId
    return {{"individualUasId", json::array({{{"gpsi", gpsi}}})}};
}

} // namespace

// Of one configuration round.
struct Management::Batch {
    std::mutex mutex;
    std::size_t left = 0;
    json failed = json::array();
};

Management::Management(
    Settings settings, Peers peers, Stores stores, const Drones& drones, ue_tracking::Cells cells)
    : settings_(std::move(settings)), peers_(std::move(peers)), stores_(stores), drones_(drones),
      cells_(std::move(cells)) {}

ue_tracking::Resources& Management::resources(Api api) {
    switch (api) {
        case Api::C2:
            return stores_.c2;
        case Api::Uss:
            return stores_.uss;
        case Api::Daa:
            return stores_.daa;
        case Api::FlightPath:
            return stores_.paths;
        default:
            return stores_.zones;
    }
}

tl::expected<std::vector<std::string>, Management::Wrong>
Management::members(const json& uas_id, const std::string& where) const {
    if (uas_id.contains("groupId") == uas_id.contains("individualUasId")) {
        return tl::make_unexpected(Wrong{where, "either groupId or individualUasId is needed"});
    }
    if (uas_id.contains("groupId")) {
        const auto group = settings_.groups.find(uas_id.at("groupId").get<std::string>());
        if (group == settings_.groups.end() || group->second.empty()) {
            return tl::make_unexpected(Wrong{where + "/groupId", "the UAS is not known"});
        }
        return group->second;
    }
    std::vector<std::string> out;
    for (const auto& uav : uas_id.at("individualUasId")) {
        const auto gpsi = peers_.gpsi_of(uav);
        if (gpsi.empty()) {
            return tl::make_unexpected(Wrong{
                where + "/individualUasId/" + std::to_string(out.size()), "the UAV is not known"});
        }
        if (std::ranges::find(out, gpsi) == out.end()) {
            out.push_back(gpsi);
        }
    }
    if (out.empty() || out.size() > 100) {
        return tl::make_unexpected(Wrong{where + "/individualUasId", "1 to 100 are possible"});
    }
    return out;
}

tl::expected<json, Management::Wrong> Management::check(Api api, const json& policy) const {
    json kept{{"policy", policy}, {"gpsis", json::array()}};
    if (api == Api::Ntz) { // for every drone here (7.11.2.2 step 1)
        if (policy.at("ntzPolicies").empty()) {
            return tl::make_unexpected(Wrong{"/ntzPolicies", "at least one is needed"});
        }
        for (const auto& [key, one] : policy.at("ntzPolicies").items()) {
            const auto where = json::json_pointer("/ntzPolicies") / key;
            try {
                const json zone = one.get<sbi_gen::NTZPolicy>();
                if (const auto why = messages::cannot_carry(zone); !why.empty()) {
                    return tl::make_unexpected(Wrong{where.to_string(), why});
                }
            } catch (const json::exception& e) {
                return tl::make_unexpected(Wrong{where.to_string(), e.what()});
            }
        }
        return kept;
    }
    if (!policy.contains("uasId") || !policy.contains("notifUri")) {
        // Both may be absent in FlightPathMonConfig; then there is no drone, or nobody to tell.
        return tl::make_unexpected(Wrong{"", "uasId and notifUri are needed"});
    }
    if (policy.contains("ldgsArea")) {
        return tl::make_unexpected(
            Wrong{"/ldgsArea", "drones are not chosen by their area, targetUasIds names them"});
    }
    const auto gpsis = members(policy.at("uasId"), "/uasId");
    if (!gpsis.has_value()) {
        return tl::make_unexpected(gpsis.error());
    }
    kept["gpsis"] = *gpsis;
    return kept;
}

std::optional<std::string> Management::create(Api api, json kept, const std::string& owner) {
    kept["owner"] = owner;
    kept["version"] = 1;
    kept["failed"] = json::array();
    const auto id = resources(api).add(kept);
    if (id.has_value()) {
        configure(api, *id, kept);
    }
    return id;
}

bool Management::replace(Api api, const std::string& id, json kept) {
    std::vector<std::string> left;
    {
        const std::lock_guard lock(mutex_);
        const auto before = resources(api).get(id);
        if (!before.has_value()) {
            return false;
        }
        kept["owner"] = before->at("owner");
        kept["version"] = before->at("version").get<int>() + 1;
        kept["failed"] = json::array();
        for (const auto& gpsi : before->at("gpsis")) {
            if (!has(kept, gpsi)) {
                left.push_back(gpsi);
            }
        }
        if (!resources(api).replace(id, kept)) {
            return false;
        }
    }
    for (const auto& gpsi : left) {
        peers_.send(gpsi, write_message(message_for(api, gpsi, nullptr)), [](const auto&) {});
    }
    configure(api, id, kept);
    return true;
}

bool Management::remove(Api api, const std::string& id) {
    json before;
    {
        const std::lock_guard lock(mutex_);
        const auto kept = resources(api).get(id);
        if (!kept.has_value() || !resources(api).remove(id)) {
            return false;
        }
        before = *kept;
        std::erase_if(suggested_,
                      [&](const auto& entry) { return entry.first.starts_with(id + " "); });
    }
    const auto gpsis = api == Api::Ntz ? drones_.all(Drones::Clock::now())
                                       : before.at("gpsis").get<std::vector<std::string>>();
    for (const auto& gpsi : gpsis) {
        peers_.send(gpsi, write_message(message_for(api, gpsi, nullptr)), [](const auto&) {});
    }
    return true;
}

Management::Policies Management::of_drone(Api api, const std::string& gpsi) const {
    Policies out;
    for (auto& [id, kept] : const_cast<Management*>(this)->resources(api).all()) {
        if (api == Api::Ntz || has(kept, gpsi)) {
            out.emplace_back(id, kept);
        }
    }
    return out;
}

bool Management::owns(Api api,
                      const std::vector<std::string>& gpsis,
                      const std::string& owner) const {
    return std::ranges::all_of(gpsis, [&](const std::string& gpsi) {
        return std::ranges::any_of(of_drone(api, gpsi), [&](const auto& entry) {
            return entry.second.at("owner") == owner;
        });
    });
}

std::vector<json> Management::zones() const {
    std::vector<json> out;
    for (const auto& [id, kept] : stores_.zones.all()) {
        for (const auto& [key, zone] : body_of(kept).at("ntzPolicies").items()) {
            out.push_back(zone);
        }
    }
    return out;
}

// `kept` null: the policy is gone. The zones are always all of them, for a drone has one set.
Element Management::message_for(Api api, const std::string& gpsi, const json* kept) const {
    const auto policy = kept == nullptr ? std::nullopt : std::optional(body_of(*kept));
    switch (api) {
        case Api::C2:
            return messages::c2_configuration(gpsi, policy.value());
        case Api::Uss:
            return messages::multi_uss(gpsi, policy);
        case Api::Daa:
            return messages::daa_policy(gpsi, policy);
        case Api::FlightPath:
            return messages::flight_path(gpsi, policy);
        default:
            return messages::no_transmit_zones(gpsi, zones());
    }
}

void Management::configure(Api api, const std::string& id, const json& kept) {
    const auto gpsis = api == Api::Ntz ? drones_.all(Drones::Clock::now())
                                       : kept.at("gpsis").get<std::vector<std::string>>();
    if (gpsis.empty()) {
        completed(api, kept, true);
        return;
    }
    const auto batch = std::make_shared<Batch>();
    batch->left = gpsis.size();
    const auto version = kept.at("version").get<int>();
    for (const auto& gpsi : gpsis) {
        peers_.send(
            gpsi,
            write_message(message_for(api, gpsi, &kept)),
            [this, api, id, version, gpsi, batch](const app_keys::PhoneSender::Reply& reply) {
                json failed;
                {
                    const std::lock_guard lock(batch->mutex);
                    if (!reply.has_value() || !messages::agreed(*reply)) {
                        batch->failed.push_back(gpsi);
                    }
                    if (--batch->left > 0) {
                        return;
                    }
                    failed = batch->failed;
                }
                json now_kept;
                {
                    const std::lock_guard lock(mutex_);
                    const auto current = resources(api).get(id);
                    if (!current.has_value() || current->at("version") != version) {
                        return; // changed or removed since
                    }
                    now_kept = *current;
                    now_kept["failed"] = failed;
                    resources(api).replace(id, now_kept);
                }
                completed(api, now_kept, failed.empty());
            });
    }
}

void Management::completed(Api api, const json& kept, bool successful) {
    const auto& policy = body_of(kept);
    const auto uri = policy.at(api == Api::C2 ? "notificationUri" : "notifUri").get<std::string>();
    switch (api) {
        case Api::C2:
            peers_.notify(uri + "/c2mode-mngt-completion",
                          {{"uasId", policy.at("uasId")},
                           {"status", successful ? "SUCCESSFUL" : "NOT_SUCCESSFUL"}});
            break;
        case Api::Uss:
            peers_.notify(
                uri, {{"event", "USS_CHG_POL_CONFIG_STATUS"}, {"polConfigStatus", successful}});
            break;
        case Api::Daa:
            peers_.notify(uri + "/daa-policy",
                          {{"status", successful ? "SUCCESSFUL" : "NOT_SUCCESSFUL"}});
            break;
        default:
            peers_.notify(uri + "/notify-comp", {{"status", successful ? "SUCCESSFUL" : "FAILED"}});
    }
}

bool Management::initiate_c2(const json& data, std::vector<std::string> gpsis) {
    json kept{{"policy", data},
              {"gpsis", std::move(gpsis)},
              {"owner", data.at("uassId")},
              {"version", 1},
              {"failed", json::array()}};
    std::string id;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& gpsi : kept.at("gpsis")) {
            for (const auto& [other, before] : of_drone(Api::C2, gpsi)) {
                if (before.at("owner") != kept.at("owner")) {
                    return false;
                }
                if (id.empty()) {
                    id = other;
                    kept["version"] = before.at("version").get<int>() + 1;
                } else if (other != id) {
                    stores_.c2.remove(other); // the drones of two become one UAS
                }
            }
        }
        if (id.empty()) {
            const auto made = stores_.c2.add(kept);
            if (!made.has_value()) {
                return false;
            }
            id = *made;
        } else {
            stores_.c2.replace(id, kept);
        }
    }
    configure(Api::C2, id, kept);
    return true;
}

bool Management::tell_all(const std::vector<std::string>& gpsis,
                          const std::function<std::vector<Element>(const std::string&)>& messages) {
    struct Round {
        std::mutex mutex;
        std::size_t left = 0;
        bool agreed = true;
        std::promise<void> done;
    };
    const auto round = std::make_shared<Round>();
    std::vector<std::pair<std::string, std::string>> all;
    for (const auto& gpsi : gpsis) {
        for (auto& message : messages(gpsi)) {
            all.emplace_back(gpsi, write_message(std::move(message)));
        }
    }
    round->left = all.size();
    if (all.empty()) {
        return true;
    }
    auto finished = round->done.get_future();
    for (auto& [gpsi, document] : all) {
        peers_.send(gpsi, std::move(document), [round](const auto& reply) {
            const std::lock_guard lock(round->mutex);
            round->agreed = round->agreed && reply.has_value() && messages::agreed(*reply);
            if (--round->left == 0) {
                round->done.set_value();
            }
        });
    }
    if (finished.wait_for(settings_.answer) != std::future_status::ready) {
        return false;
    }
    const std::lock_guard lock(round->mutex);
    return round->agreed;
}

Management::Told Management::change_uss(const json& request,
                                        const std::vector<std::string>& gpsis,
                                        const std::string& owner) {
    const auto& target = request.at("targetUssId");
    for (const auto& gpsi : gpsis) {
        const auto policies = of_drone(Api::Uss, gpsi);
        if (!std::ranges::any_of(policies, [&](const auto& entry) {
                const auto multi = body_of(entry.second).value("multiUssPol", json::object());
                const auto allowed = multi.value("allowedTgtUsss", json::array());
                return entry.second.at("owner") == owner &&
                       std::ranges::any_of(
                           allowed, [&](const auto& uss) { return uss.at("ussId") == target; });
            })) {
            return Told::NoPolicy;
        }
    }
    return tell_all(gpsis,
                    [&](const std::string& gpsi) {
                        return std::vector{messages::uss_change(gpsi, request)};
                    })
               ? Told::Yes
               : Told::NotReached;
}

Management::Told Management::inform_daa(const json& events,
                                        const std::vector<std::string>& gpsis,
                                        const std::string& owner) {
    if (!owns(Api::Daa, gpsis, owner)) {
        return Told::NoPolicy;
    }
    return tell_all(gpsis,
                    [&](const std::string& gpsi) {
                        std::vector<Element> out; // the schema has room for one event
                        for (const auto& event : events) {
                            out.push_back(messages::daa_server_event(gpsi, event));
                        }
                        return out;
                    })
               ? Told::Yes
               : Told::NotReached;
}

json Management::place_of(const std::string& gpsi) const {
    const auto places = peers_.places();
    const auto it = places.find(gpsi);
    return it == places.end() ? json::object() : it->second.location;
}

Management::Answer Management::from_drone(const std::string& gpsi, const Element& message) {
    if (!drones_.get(gpsi, Drones::Clock::now()).has_value()) {
        return {.status = 403}; // 23.255: the UAE server has a session with a registered client
    }
    // Whoever it says it is has to be itself: the GPSI of its SIM, or a UAS that it belongs to.
    for (const char* name : {"UAS-id", "UAV-id", "UAE-client-id"}) {
        const auto* said = message.child(name);
        if (said == nullptr) {
            continue;
        }
        const auto id = said->children.empty() ? said->text : said->children.front().text;
        const auto group = settings_.groups.find(id);
        const bool own = id == gpsi || peers_.gpsi_of({{"caaId", id}}) == gpsi ||
                         (group != settings_.groups.end() &&
                          std::ranges::find(group->second, gpsi) != group->second.end());
        if (!own) {
            return {.status = 403};
        }
    }
    using Handler = Answer (Management::*)(const std::string&, const Element&);
    constexpr std::array<std::pair<std::string_view, Handler>, 8> kHandlers{{
        {"c2-communication-mode-notification-info", &Management::selected_c2},
        {"c2-operation-mode-switching-performed", &Management::switched_c2},
        {"DAA-client-event-info", &Management::daa_event},
        {"flight-path-event-report", &Management::path_report},
        {"USS-change-notification-info", &Management::uss_changed},
        {"NTZ-notification", &Management::zone_notice},
        {"UAV-application-message-info", &Management::to_nearby},
        {"Subscribe-host-UAV-dynamic-info", &Management::host},
    }};
    const Element wrapped{.name = "", .children = {{.name = message.name}}};
    const auto is = [&](std::string_view name) { return wrapped.child(name) != nullptr; };
    if (is("c2-related-trigger-event-report")) {
        return switch_c2(gpsi);
    }
    if (is("new-NTZ-policy-info")) {
        return {.message = messages::no_transmit_zones(gpsi, zones(), "new-NTZ-policy-info")};
    }
    const auto* const it =
        std::ranges::find_if(kHandlers, [&](const auto& entry) { return is(entry.first); });
    return it == kHandlers.end() ? Answer{.status = 400} : (this->*it->second)(gpsi, message);
}

// 7.4.2.3.
Management::Answer Management::selected_c2(const std::string& gpsi, const Element& message) {
    const auto mine = of_drone(Api::C2, gpsi);
    if (mine.empty()) {
        return {.status = 403};
    }
    const auto& [id, kept] = mine.front();
    const auto& policy = body_of(kept);
    const auto primary = messages::c2_mode_of(
        message.value("selected-primary-C2-communication-mode"), policy.at("allowedC2CommModes"));
    if (primary.empty()) {
        return {.status = 400};
    }
    json notice{{"uasId", policy.at("uasId")}, {"selPrimaryC2CommMode", primary}};
    if (const auto words = message.value("selected-secondary-C2-communication-mode");
        !words.empty()) {
        const auto secondary = messages::c2_mode_of(words, policy.at("allowedC2CommModes"));
        if (secondary.empty()) {
            return {.status = 400};
        }
        notice["selSecondaryC2CommMode"] = secondary;
    }
    {
        const std::lock_guard lock(mutex_);
        if (auto current = stores_.c2.get(id); current.has_value()) {
            (*current)["mode"] = primary;
            stores_.c2.replace(id, *current);
            tell_mode(gpsi, primary);
        }
    }
    const auto taken = peers_.ask(
        policy.at("notificationUri").get<std::string>() + "/inform-selec-c2mode", notice);
    // Written so in the schema.
    return {
        .message = Element{
            .name = "c2-communication-mode-notification-info",
            .children = {{.name = "acknowlegement",
                          .text = taken.has_value() && taken->first / 100 == 2 ? "yes" : "no"}}}};
}

// 7.4.2.4. What the drone reports is that a threshold of its policy was crossed on the link it uses
// now. The first change that the policy names from there decides, in the order of the consumer.
Management::Answer Management::switch_c2(const std::string& gpsi) {
    const auto mine = of_drone(Api::C2, gpsi);
    if (mine.empty()) {
        return {.status = 403};
    }
    const auto& [id, kept] = mine.front();
    const auto& policy = body_of(kept);
    const auto mode = kept.value("mode", policy.at("primaryC2CommMode").get<std::string>());
    // Direct C2 needs both near each other. When a place is not known it is not chosen.
    const auto near = [&] {
        const auto places = peers_.places();
        std::vector<ue_tracking::Coordinates> at;
        for (const auto& one : kept.at("gpsis")) {
            const auto it = places.find(one.get<std::string>());
            const auto found = it == places.end()
                                   ? std::nullopt
                                   : ue_tracking::coordinates_of(it->second.location, cells_);
            if (!found.has_value()) {
                return false;
            }
            at.push_back(*found);
        }
        return at.size() == 2 &&
               ue_tracking::metres_between(at[0], at[1]) <= settings_.direct_range;
    };
    std::string type;
    std::string next;
    for (const auto& wanted : policy.at("c2CommModeSwitchTypes")) {
        const auto name = wanted.get<std::string>();
        const auto separator = name.find("_TO_");
        const auto from = name.substr(0, separator);
        const auto to = separator == std::string::npos ? "" : name.substr(separator + 4);
        if (separator == std::string::npos || !mode.starts_with(from)) {
            continue;
        }
        // NETWORK_ASSISTED_C2 and NETWORK_ASSISTED, for one, are the same mode.
        const auto target =
            messages::c2_mode_of(messages::words_of(to), policy.at("allowedC2CommModes"));
        if (target.empty() || (to.starts_with("DIRECT") && !near())) {
            continue;
        }
        type = name;
        next = target;
        break;
    }
    if (type.empty()) {
        return {.status = 403};
    }
    // Asked for every change, though the specification only has it for the one to USS/UTM.
    const auto agreed =
        peers_.ask(policy.at("notificationUri").get<std::string>() + "/inform-c2mode-switch",
                   {{"uaeServerId", settings_.server_id},
                    {"uasId", policy.at("uasId")},
                    {"c2CommModeSwitchType", type},
                    {"switchingCause",
                     mode.starts_with("DIRECT") ? "DIRECT_LINK_QUALITY_DEGRADATION"
                                                : "ACTIVE_LINK_DEGRADATION"}});
    bool yes = agreed.has_value() && agreed->first == 204;
    if (agreed.has_value() && agreed->first == 200) {
        const auto result = json::parse(agreed->second, nullptr, false);
        yes = result.is_object() && result.contains("c2OpConfirmed") &&
              result.at("c2OpConfirmed") == true;
    }
    if (!yes) {
        return {.status = 403};
    }
    const std::lock_guard lock(mutex_);
    if (auto current = stores_.c2.get(id); current.has_value()) {
        (*current)["before"] = mode;
        (*current)["mode"] = next;
        stores_.c2.replace(id, *current);
        tell_mode(gpsi, next);
    }
    return {.message = messages::c2_switching(settings_.server_id, type)};
}

Management::Answer Management::switched_c2(const std::string& gpsi, const Element& message) {
    if (message.value("result") == "negative") {
        const std::lock_guard lock(mutex_);
        for (auto& [id, kept] : of_drone(Api::C2, gpsi)) {
            if (kept.contains("before")) {
                kept["mode"] = kept.at("before");
                stores_.c2.replace(id, kept);
                tell_mode(gpsi, kept.at("before"));
            }
        }
    }
    return {};
}

// ADR-1004: over which link a drone is flown now, for prices that depend on it.
void Management::tell_mode(const std::string& gpsi, const json& mode) const {
    if (peers_.fact) {
        peers_.fact(gpsi, "c2-mode", mode);
    }
}

// 7.7.2.2.1.
Management::Answer Management::daa_event(const std::string& gpsi, const Element& message) {
    const auto event = messages::daa_event(message);
    if (!event.has_value()) {
        spdlog::info("uae: a DAA event of a drone cannot be read: {}", event.error());
        return {.status = 400};
    }
    const auto mine = of_drone(Api::Daa, gpsi);
    if (mine.empty()) {
        return {.status = 403};
    }
    bool taken = true;
    auto known = json::array(); // what the drone systems know beside it
    for (const auto& [id, kept] : mine) {
        const auto answer =
            peers_.ask(body_of(kept).at("notifUri").get<std::string>() + "/daa-events",
                       {{"uasId", only(gpsi)}, {"daaEventsInfo", json::array({*event})}});
        taken = taken && answer.has_value() && answer->first / 100 == 2;
        if (answer.has_value() && answer->first == 200) {
            try {
                const json more = json::parse(answer->second).get<sbi_gen::DAAEventsInfo>();
                known.insert(
                    known.end(), more.at("daaEventsInfo").begin(), more.at("daaEventsInfo").end());
            } catch (const json::exception& e) {
                spdlog::warn("uae: the answer to a DAA event cannot be read: {}", e.what());
            }
        }
    }
    const auto& back = known.empty() ? *event : known.front();
    return {.message = Element{
                .name = "DAA-client-event-info-ack",
                .children = {
                    {.name = "acknowledgement", .text = taken ? "yes" : "no"},
                    {.name = "UAS-id", .text = gpsi},
                    {.name = "UAE-layer-detected-information", .text = back.value("alert", "")},
                    {.name = "UAS-identity", .text = back.at("uasId").dump()},
                    {.name = "Location-information", .text = back.at("uasLocInfo").dump()}}}};
}

// 7.9.2.3.
Management::Answer Management::path_report(const std::string& gpsi, const Element& message) {
    const auto events = messages::path_events(message, place_of(gpsi), now());
    if (events.uu.empty() && events.pc5.empty()) {
        return {.status = 400};
    }
    const auto mine = of_drone(Api::FlightPath, gpsi);
    if (mine.empty()) {
        return {.status = 403};
    }
    for (const auto& [id, kept] : mine) {
        json notice{{"configId", id}};
        if (!events.uu.empty()) {
            notice["reportsUuPc5"] = events.uu;
        }
        if (!events.pc5.empty()) {
            notice["reportsPc5"] = events.pc5;
        }
        peers_.notify(body_of(kept).at("notifUri").get<std::string>() + "/notify-events", notice);
    }
    return {};
}

// 7.6.2.4.
Management::Answer Management::uss_changed(const std::string& gpsi, const Element& message) {
    const auto target = message.value("Target-USS-information");
    if (target.empty()) {
        return {.status = 400};
    }
    const auto mine = of_drone(Api::Uss, gpsi);
    if (mine.empty()) {
        return {.status = 403};
    }
    for (const auto& [id, kept] : mine) {
        peers_.notify(body_of(kept).at("notifUri").get<std::string>(),
                      {{"event", "UAE_CLIENT_ASSIST_USS_CHG"}, {"tgtUssId", target}});
    }
    return {};
}

// 7.11.2.3. To those who want to hear of this event.
Management::Answer Management::zone_notice(const std::string& gpsi, const Element& message) {
    const auto event = messages::ntz_event(message, place_of(gpsi), now());
    if (!event.has_value()) {
        spdlog::info("uae: an NTZ notification of a drone cannot be read: {}", event.error());
        return {.status = 400};
    }
    for (const auto& [id, kept] : stores_.zones.all()) {
        const auto& policy = body_of(kept);
        if (std::ranges::any_of(policy.at("ntzPolicies"), [&](const json& zone) {
                return !zone.contains("ntzEvents") ||
                       std::ranges::find(zone.at("ntzEvents"), event->at("event")) !=
                           zone.at("ntzEvents").end();
            })) {
            peers_.notify(policy.at("notifUri").get<std::string>() + "/notify-events",
                          {{"configId", id}, {"reports", json::array({*event})}});
        }
    }
    return {};
}

// TS 24.257 6.2.2: from one drone to those around it.
Management::Answer Management::to_nearby(const std::string& gpsi, const Element& message) {
    const auto payload = message.value("application-payload");
    const auto range = message.value("application-defined-proximity-range-info");
    double metres = 0;
    const auto [end, error] = std::from_chars(range.data(), range.data() + range.size(), metres);
    if (payload.empty() || error != std::errc() || end != range.data() + range.size() ||
        !(metres > 0)) {
        return {.status = 400};
    }
    const auto places = peers_.places();
    const auto it = places.find(gpsi);
    const bool known =
        it != places.end() && ue_tracking::coordinates_of(it->second.location, cells_).has_value();
    for (const auto& other : ue_tracking::near(gpsi, metres, places, cells_)) {
        if (drones_.get(other.gpsi, Drones::Clock::now()).has_value()) {
            peers_.send(other.gpsi,
                        write_message(messages::application_message(gpsi, payload)),
                        [](const auto&) {});
        }
    }
    return {.message =
                Element{.name = "UAV-application-message-info",
                        .children = {{.name = "acknowlegement", .text = known ? "yes" : "no"}}}};
}

// TS 24.257 6.9.2.1. One of each drone, a new one takes the place of the old.
Management::Answer Management::host(const std::string& gpsi, const Element& message) {
    const auto range = message.value("application-defined-proximity-range-info");
    double metres = 0;
    const auto [end, error] = std::from_chars(range.data(), range.data() + range.size(), metres);
    Element out{.name = "Subscribe-host-UAV-dynamic-info",
                .children = {{.name = "UAS-id", .text = gpsi},
                             {.name = "application-defined-proximity-range-info", .text = range}}};
    std::optional<std::string> id;
    if (error == std::errc() && end == range.data() + range.size() && metres > 0) {
        const std::lock_guard lock(mutex_);
        for (const auto& [old, kept] : stores_.hosts.all()) {
            if (kept.at("gpsi") == gpsi) {
                stores_.hosts.remove(old);
            }
        }
        near_.erase(gpsi);
        id = stores_.hosts.add({{"gpsi", gpsi}, {"range", metres}});
    }
    if (id.has_value()) {
        out.children.push_back({.name = "subscription-ID", .text = *id});
    }
    out.children.push_back({.name = "result", .text = id.has_value() ? "positive" : "negative"});
    return {.message = std::move(out)};
}

void Management::registered(const std::string& gpsi) {
    for (const auto api : {Api::C2, Api::Uss, Api::Daa, Api::FlightPath}) {
        for (const auto& [id, kept] : of_drone(api, gpsi)) {
            peers_.send(gpsi,
                        write_message(message_for(api, gpsi, &kept)),
                        [this, api, id, gpsi](const app_keys::PhoneSender::Reply& reply) {
                            if (!reply.has_value() || !messages::agreed(*reply)) {
                                return;
                            }
                            json complete;
                            {
                                const std::lock_guard lock(mutex_);
                                auto current = resources(api).get(id);
                                if (!current.has_value()) {
                                    return;
                                }
                                auto& failed = (*current)["failed"];
                                const auto it = std::find(failed.begin(), failed.end(), json(gpsi));
                                if (it == failed.end()) {
                                    return;
                                }
                                failed.erase(it);
                                resources(api).replace(id, *current);
                                if (!failed.empty()) {
                                    return;
                                }
                                complete = *current;
                            }
                            completed(api, complete, true); // the last that was missing
                        });
        }
    }
    if (const auto all = zones(); !all.empty()) {
        peers_.send(
            gpsi, write_message(messages::no_transmit_zones(gpsi, all)), [](const auto&) {});
    }
}

void Management::gone(const std::string& gpsi) {
    const std::lock_guard lock(mutex_);
    for (const auto& [id, kept] : stores_.hosts.all()) {
        if (kept.at("gpsi") == gpsi) {
            stores_.hosts.remove(id);
        }
    }
    inside_.erase(gpsi);
    near_.erase(gpsi);
}

std::set<std::string> Management::wanted() const {
    std::set<std::string> out;
    for (const auto* store : {&stores_.c2, &stores_.uss, &stores_.daa, &stores_.paths}) {
        for (const auto& [id, kept] : store->all()) {
            for (const auto& gpsi : kept.at("gpsis")) {
                out.insert(gpsi.get<std::string>());
            }
        }
    }
    for (const auto& [id, kept] : stores_.hosts.all()) {
        out.insert(kept.at("gpsi").get<std::string>());
    }
    if (settings_.follow_drones) {
        out.merge([&] {
            const auto all = drones_.all(Drones::Clock::now());
            return std::set<std::string>(all.begin(), all.end());
        }());
    }
    return out;
}

void Management::moved(const std::string& gpsi) {
    const auto place = place_of(gpsi);
    if (!place.empty()) {
        leaves_uss(gpsi, place);
        if (settings_.follow_drones) {
            enforce(gpsi, place);
        }
    }
    for (const auto& [id, kept] : stores_.hosts.all()) { // whoever moved may be near any host
        tell_host(id);
    }
}

// 7.6.2.5: it is where its USS does not serve, and another that it may change to does.
void Management::leaves_uss(const std::string& gpsi, const json& place) {
    for (const auto& [id, kept] : of_drone(Api::Uss, gpsi)) {
        const auto& policy = body_of(kept);
        if (!policy.contains("multiUssPol")) {
            continue;
        }
        const auto& multi = policy.at("multiUssPol");
        const auto key = id + " " + gpsi;
        if (ue_tracking::in_area(multi.at("ussChangeArea"), place, cells_) != false) {
            const std::lock_guard lock(mutex_);
            suggested_.erase(key);
            continue;
        }
        json change{{"servingUssId", multi.at("servingUssId")},
                    {"mobilityEvent", "OUT_OF_USS_SERV_AREA"}};
        json notice{{"event", "UAE_SERVER_TRIGG_USS_CHG"}};
        std::string target = "-"; // none serves there, which is told as well
        for (const auto& uss : multi.value("allowedTgtUsss", json::array())) {
            if (uss.at("ussId") != multi.at("servingUssId") &&
                ue_tracking::in_area(uss.at("ussServArea"), place, cells_) == true) {
                target = uss.at("ussId").get<std::string>();
                change["targetUssId"] = target;
                change["lunId"] = uss.at("lunId");
                notice["tgtUssId"] = target;
                break;
            }
        }
        notice["ussChgInfo"] = change;
        {
            const std::lock_guard lock(mutex_);
            auto& last = suggested_[key];
            if (last == target) {
                continue;
            }
            last = target;
        }
        peers_.notify(policy.at("notifUri").get<std::string>(), notice);
    }
}

// 7.11.2.4, with the places from the NEF for those of the LMS.
void Management::enforce(const std::string& gpsi, const json& place) {
    for (const auto& [id, kept] : stores_.zones.all()) {
        const auto& policy = body_of(kept);
        for (const auto& [key, zone] : policy.at("ntzPolicies").items()) {
            const auto now_in = ue_tracking::in_area(zone.at("ntzArea"), place, cells_);
            const auto name = id + " " + key;
            {
                const std::lock_guard lock(mutex_);
                auto& zones_in = inside_[gpsi];
                if (!now_in.has_value() || zones_in.contains(name) == *now_in) {
                    continue;
                }
                if (*now_in) {
                    zones_in.insert(name);
                } else {
                    zones_in.erase(name);
                }
            }
            const bool entered = *now_in;
            const auto time = now();
            json report{{"event", entered ? "IMMINENT_ENTRY" : "EXIT"},
                        {"ntzTransInfo",
                         {{"status", entered ? "OFF" : "ON"}, {"freqBands", zone.at("freqBands")}}},
                        {"timestamp", time},
                        {"location", place}};
            const auto uri = policy.at("notifUri").get<std::string>() + "/notify-events";
            const json notice{{"configId", id}, {"reports", json::array({report})}};
            peers_.send(gpsi,
                        write_message(messages::enforce_zone(
                            gpsi, entered ? std::optional<json>(zone) : std::nullopt, time)),
                        [this, uri, notice](const app_keys::PhoneSender::Reply& reply) {
                            if (reply.has_value() && messages::agreed(*reply)) {
                                peers_.notify(uri, notice); // it has switched
                            }
                        });
        }
    }
}

// TS 24.257 6.9.2.2. The same drones at the same places are told once.
void Management::tell_host(const std::string& id) {
    const auto kept = stores_.hosts.get(id);
    if (!kept.has_value()) {
        return;
    }
    const auto gpsi = kept->at("gpsi").get<std::string>();
    const auto places = peers_.places();
    const auto around = nearby(gpsi, kept->at("range").get<double>(), places, cells_);
    {
        const std::lock_guard lock(mutex_);
        auto& last = near_[gpsi];
        if (last == around || (last.is_null() && around.empty())) {
            return;
        }
        last = around;
    }
    if (!around.empty()) {
        peers_.send(
            gpsi,
            write_message(messages::host_dynamic_info(id, places.at(gpsi).location, around)),
            [](const auto&) {});
    }
}

} // namespace uae
