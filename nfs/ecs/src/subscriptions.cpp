#include "subscriptions.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <utility>

namespace ecs {

using nlohmann::json;

namespace {

constexpr auto kPatience = std::chrono::seconds(3); // for the NEF, while a phone waits

std::int64_t milliseconds(Clock::time_point time) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

} // namespace

json to_json(const Kept& kept) {
    json out{{"owner", kept.owner},
             {"content", kept.content},
             {"told", kept.told},
             {"place", kept.place}};
    if (kept.expires.has_value()) {
        out["expires"] = milliseconds(*kept.expires);
    }
    return out;
}

Kept kept_of(const json& stored) {
    Kept out{.owner = stored.at("owner").get<std::string>(),
             .expires = std::nullopt,
             .content = stored.at("content"),
             .told = stored.at("told"),
             .place = stored.at("place")};
    if (stored.contains("expires")) {
        out.expires =
            Clock::time_point(std::chrono::milliseconds(stored.at("expires").get<std::int64_t>()));
    }
    return out;
}

Provisioning::Provisioning(Settings settings,
                           ue_tracking::Resources& servers,
                           ue_tracking::Resources& subscriptions,
                           ue_tracking::Resources& of_partners,
                           nf_config::StateMap& phones,
                           const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), servers_(servers), subscriptions_(subscriptions),
      of_partners_(of_partners),
      partners_(settings_.partners, settings_.nrf_base, settings_.instance_id, tls),
      nef_client_(tls), asking_(tls), phones_client_(tls),
      nef_token_(asking_,
                 settings_.nrf_base + "/oauth2/token",
                 settings_.instance_id,
                 "3gpp-monitoring-event",
                 "NEF"),
      tracker_(nef_client_,
               settings_.nef_base,
               settings_.nrf_base,
               settings_.instance_id,
               settings_.callback_base,
               phones,
               [this](const std::string&) { changed(); }) {
    asking_.set_timeouts(kPatience, kPatience);
    phones_client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

void Provisioning::stop() {
    follows_.stop();
    notices_.stop();
}

std::vector<Server> Provisioning::servers() const {
    std::vector<Server> out;
    for (const auto& [id, stored] : servers_.all()) {
        auto kept = kept_of(stored);
        out.push_back({.profile = std::move(kept.content), .expires = kept.expires});
    }
    return out;
}

// From what is followed already, else one report (TS 29.122 5.3, TS29122_MonitoringEvent.yaml).
json Provisioning::locate(const std::string& gpsi) {
    auto place = json::object();
    if (gpsi.empty() || settings_.nef_base.empty()) {
        return place;
    }
    if (const auto followed = tracker_.state_of(gpsi);
        followed.has_value() && followed->location.contains("userLocation")) {
        return followed->location.at("userLocation");
    }
    json wanted{{"notificationDestination",
                 settings_.callback_base + "/" + sbi_core::uri::encode_path_segment(gpsi)},
                {"monitoringType", "LOCATION_REPORTING"},
                {"locationType", "CURRENT_LOCATION"},
                {"immediateRep", true},
                {"maximumNumberOfReports", 1}};
    if (gpsi.starts_with("msisdn-")) {
        wanted["msisdn"] = gpsi.substr(7);
    } else if (gpsi.starts_with("extid-")) {
        wanted["externalId"] = gpsi.substr(6);
    } else {
        return place;
    }
    const auto token = nef_token_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("ecs: no token for the NEF: {}", token.error());
        return place;
    }
    const auto call = [&](const char* method, const std::string& url, const std::string& body) {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.headers.emplace("authorization", "Bearer " + *token);
        if (!body.empty()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body;
        }
        return asking_.send(req);
    };
    const auto resp =
        call("POST",
             settings_.nef_base + "/3gpp-monitoring-event/v1/" +
                 sbi_core::uri::encode_path_segment(settings_.instance_id) + "/subscriptions",
             wanted.dump());
    if (!resp.has_value() || (resp->status != 200 && resp->status != 201)) {
        spdlog::warn("ecs: the NEF does not say where a phone is: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return place;
    }
    const auto answer = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    if (answer.is_object()) {
        // 200: the report itself. 201: a subscription that has it.
        const auto report =
            resp->status == 200 ? answer : answer.value("monitoringEventReport", json::object());
        place = report.value("/locationInfo/userLocation"_json_pointer, json::object());
    }
    const auto location = resp->headers.find("location");
    if (resp->status == 201 && location != resp->headers.end()) {
        const auto& at = location->second;
        const auto ended = call("DELETE", at.starts_with("/") ? settings_.nef_base + at : at, "");
        if (!ended.has_value() || ended->status / 100 != 2) {
            spdlog::warn("ecs: a subscription stays at the NEF");
        }
    }
    return place;
}

json Provisioning::answer(Wanted wanted, const std::string& gpsi) {
    if (!wanted.place.known()) {
        wanted.user_location = locate(gpsi);
        add_user_location(wanted.place, wanted.user_location);
    }
    auto found =
        edn_configuration(servers(), wanted, settings_.edns, Clock::now(), settings_.valid);
    // TS 23.558 8.17.2.4: "when required to retrieve [...] from a partner ECS".
    return found.empty() ? partners_.ask(wanted) : found;
}

json Provisioning::answer(const Partner& partner, const json& request) const {
    return edn_configuration(shared_with(partner, servers()),
                             wanted_by_partner(request),
                             settings_.edns,
                             Clock::now(),
                             settings_.valid);
}

json Provisioning::answer(Kept& subscription) {
    subscription.place = locate(subscription.content.value("ueId", ""));
    auto wanted = wanted_of(subscription.content);
    add_user_location(wanted.place, subscription.place);
    return edn_configuration(servers(), wanted, settings_.edns, Clock::now(), settings_.valid);
}

void Provisioning::changed() {
    if (telling_.exchange(true)) {
        return; // it is waiting and will see this change too
    }
    if (!notices_.try_post([this] {
            telling_ = false;
            tell();
            tell_partners();
        })) {
        telling_ = false;
    }
}

void Provisioning::tell() {
    const auto servers_now = servers();
    for (const auto& [id, stored] : subscriptions_.all()) {
        const auto kept = kept_of(stored);
        if (kept.over(Clock::now())) {
            continue;
        }
        auto wanted = wanted_of(kept.content);
        // Only what is known already: a change of the place comes by itself.
        const auto phone = tracker_.state_of(kept.content.value("ueId", ""));
        add_user_location(wanted.place,
                          phone.has_value() ? phone->location.value("userLocation", kept.place)
                                            : kept.place);
        const auto now =
            edn_configuration(servers_now, wanted, settings_.edns, Clock::now(), settings_.valid);
        const auto news = without_times(now);
        if (news == kept.told) {
            continue;
        }
        // The YAML has no notification without a server: that all are gone is only remembered.
        if (!now.empty() && !send(kept.content.at("notificationDestination").get<std::string>(),
                                  {{"subId", id}, {"ednCnfgInfo", now}})) {
            continue; // the next change tries again
        }
        // It may have been changed or removed meanwhile.
        if (auto latest = subscriptions_.get(id); latest.has_value()) {
            (*latest)["told"] = news;
            subscriptions_.replace(id, std::move(*latest));
        }
    }
}

// ServProvNotif, TS 29.558 6.5.2.6.
void Provisioning::tell_partners() {
    for (const auto& [id, stored] : of_partners_.all()) {
        const auto kept = kept_of(stored);
        const auto* partner = partner_of(partners(), kept.owner);
        if (kept.over(Clock::now()) || partner == nullptr) {
            continue; // the agreement may have ended
        }
        const auto now = answer(*partner, kept.content);
        const auto news = without_times(now);
        if (news == kept.told ||
            (!now.empty() && !send(kept.content.at("notifUri").get<std::string>(),
                                   {{"subscId", id}, {"ednConfigInfo", now}}))) {
            continue;
        }
        if (auto latest = of_partners_.get(id); latest.has_value()) {
            (*latest)["told"] = news;
            of_partners_.replace(id, std::move(*latest));
        }
    }
}

bool Provisioning::send(const std::string& uri, const json& body) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = uri;
    req.headers.emplace("content-type", "application/json");
    req.body = body.dump();
    const auto resp = phones_client_.send(req);
    if (!resp.has_value() || resp->status / 100 != 2) {
        spdlog::warn("ecs: a notification was not taken: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return false;
    }
    return true;
}

void Provisioning::follow_soon() {
    if (settings_.nef_base.empty()) {
        return;
    }
    if (!follows_.try_post([this] {
            std::set<std::string> wanted;
            for (const auto& [id, stored] : subscriptions_.all()) {
                const auto gpsi = stored.at("content").value("ueId", "");
                if (gpsi.starts_with("msisdn-") || gpsi.starts_with("extid-")) {
                    wanted.insert(gpsi);
                }
            }
            tracker_.follow(wanted);
        })) {
        spdlog::warn("ecs: too much to ask the NEF for, it is done later");
    }
}

void Provisioning::expire() {
    const auto now = Clock::now();
    bool servers_gone = false;
    bool phones_gone = false;
    for (const auto& [id, stored] : servers_.all()) {
        if (const auto kept = kept_of(stored); kept.over(now)) {
            spdlog::info("ecs: the registration of {} was not renewed",
                         kept.content.value("eesId", ""));
            servers_gone = servers_.remove(id) || servers_gone;
        }
    }
    for (const auto& [id, stored] : subscriptions_.all()) {
        if (kept_of(stored).over(now)) {
            phones_gone = subscriptions_.remove(id) || phones_gone;
        }
    }
    for (const auto& [id, stored] : of_partners_.all()) {
        if (kept_of(stored).over(now)) {
            of_partners_.remove(id);
        }
    }
    if (servers_gone) {
        changed();
    }
    if (phones_gone) {
        follow_soon();
    }
}

} // namespace ecs
