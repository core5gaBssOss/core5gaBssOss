#include "watches.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <set>
#include <utility>

#include "discovery.hpp"

namespace ees {

using nlohmann::json;
using Clock = Registrations::Clock;

namespace {

constexpr const char* kAvailability = "EAS_AVAILABILITY_CHANGE";
constexpr const char* kDynamic = "EAS_DYNAMIC_INFO_CHANGE";

// The flags of EasDynamicInfoFilterData, and what they are about in an EASProfile. An EASProfile
// has no description, so nothing changes for `easDesc`.
struct Part {
    const char* flag;
    std::array<const char*, 2> attributes;
};
constexpr std::array<Part, 9> kParts{{{"easStatus", {"status", "statusVal"}},
                                      {"easAcIds", {"acIds", nullptr}},
                                      {"easDesc", {nullptr, nullptr}},
                                      {"easPt", {"endPt", nullptr}},
                                      {"easFeature", {"easFeats", nullptr}},
                                      {"easSchedule", {"scheds", nullptr}},
                                      {"svcArea", {"svcArea", nullptr}},
                                      {"svcKpi", {"svcKpi", nullptr}},
                                      {"svcCont", {"svcContSupp", nullptr}}}};

json parts_of(const json& profile, const json* filter) {
    json out = json::object();
    for (const auto& part : kParts) {
        if (filter != nullptr && !filter->value(part.flag, false)) {
            continue;
        }
        for (const char* name : part.attributes) {
            if (name != nullptr && profile.contains(name)) {
                out[name] = profile.at(name);
            }
        }
    }
    return out;
}

// The entry of easDynInfoFilter for this server. Its `eecId` is, by its description, "the
// application identifier of the EAS".
const json* filter_for(const json& subscription, const json& eas_id) {
    for (const auto& one : subscription.at("easDynInfoFilter").at("dynInfoFilter")) {
        if (one.at("eecId") == eas_id) {
            return &one;
        }
    }
    return nullptr;
}

} // namespace

std::optional<std::string> watch_error(const json& subscription) {
    const auto event = subscription.at("easEventType").get<std::string>();
    if (event != kAvailability && event != kDynamic) {
        return "easEventType: " + event + " is not supported";
    }
    if (subscription.value("easDiscoveryFilter", json::object()).contains("appGroupProfile")) {
        return "easDiscoveryFilter/appGroupProfile is not supported";
    }
    if (const auto filter = filter_error(subscription)) {
        return *filter + " is not supported";
    }
    if (subscription.value("eecTriggerRequest", false)) {
        return "eecTriggerRequest is not supported";
    }
    if (subscription.contains("easDynInfoFilter")) {
        if (event != kDynamic) {
            return std::string("easDynInfoFilter is for ") + kDynamic;
        }
        for (const auto& one : subscription.at("easDynInfoFilter").at("dynInfoFilter")) {
            if (one.contains("easEndPoint")) {
                return "easDynInfoFilter/dynInfoFilter/easEndPoint is not supported";
            }
        }
    }
    if (!subscription.value("notificationDestination", "").starts_with("https://")) {
        return "notificationDestination: an https URI is needed, there is no other way to tell a "
               "phone";
    }
    return std::nullopt;
}

json to_json(const Watch& watch) {
    json out{{"owner", watch.owner},
             {"content", watch.content},
             {"told", watch.told},
             {"place", watch.place}};
    if (watch.expires.has_value()) {
        out["expires"] =
            std::chrono::duration_cast<std::chrono::milliseconds>(watch.expires->time_since_epoch())
                .count();
    }
    return out;
}

Watch watch_of(const json& stored) {
    Watch out{.owner = stored.at("owner").get<std::string>(),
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

Seen watched(const json& subscription,
             const json& place,
             const std::vector<Registrations::Registration>& servers) {
    // As the request for a discovery would be.
    json request = json::object();
    for (const auto& [from, to] : {std::pair{"easDiscoveryFilter", "easDiscoveryFilter"},
                                   std::pair{"easSvcContinuity", "eecSvcContinuity"}}) {
        if (subscription.contains(from)) {
            request[to] = subscription.at(from);
        }
    }
    if (!place.empty()) {
        request["locInf"]["userLocation"] = place;
    }
    const bool dynamic = subscription.at("easEventType") == kDynamic;
    const bool filtered = subscription.contains("easDynInfoFilter");
    Seen out;
    for (const auto& server : servers) {
        const auto& profile = server.profile;
        if (place.empty() &&
            !profile.value("/svcArea/topServAr"_json_pointer, json::object()).empty()) {
            continue;
        }
        auto fitting = profile;
        if (dynamic) { // that it is out of service is what the phone wants to hear
            fitting.erase("status");
            fitting.erase("statusVal");
        }
        const auto& eas_id = profile.at("easId");
        const auto* const filter = filtered ? filter_for(subscription, eas_id) : nullptr;
        if ((filtered && filter == nullptr) || !fits(fitting, request)) {
            continue;
        }
        // One application may be at several places: its address tells them apart, but for a phone
        // that watches the address.
        const auto key =
            dynamic ? server.id : eas_id.get<std::string>() + profile.at("endPt").dump();
        out.state[key] = dynamic ? parts_of(profile, filter) : json::object();
        json one{{"eas", profile}};
        if (server.expires.has_value()) {
            one["lifeTime"] = sbi_core::format_rfc3339(*server.expires);
        }
        out.found[key] = std::move(one);
    }
    return out;
}

json news(const json& subscription, const json& told, const Seen& now, std::size_t most) {
    json out = json::array();
    if (now.state == told) {
        return out;
    }
    const bool dynamic = subscription.at("easEventType") == kDynamic;
    for (const auto& [key, found] : now.found.items()) {
        // A server that is new has no information that changed: it is only remembered.
        const bool changed = told.contains(key) && told.at(key) != now.state.at(key);
        if (out.size() < most && (!dynamic || changed)) {
            out.push_back(found);
        }
    }
    return out;
}

Watches::Watches(Settings settings,
                 const Registrations& servers,
                 ue_tracking::Resources& subscriptions,
                 nf_config::StateMap& phones,
                 const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), servers_(servers), subscriptions_(subscriptions),
      nef_client_(tls), phones_client_(tls), locator_({.nef_base = settings_.nef_base,
                                                       .nrf_base = settings_.nrf_base,
                                                       .own_id = settings_.instance_id,
                                                       .callback_base = settings_.callback_base,
                                                       .log_name = "ees"},
                                                      tls),
      tracker_(nef_client_,
               settings_.nef_base,
               settings_.nrf_base,
               settings_.instance_id,
               settings_.callback_base,
               phones,
               [this](const std::string&) { changed(); }) {
    phones_client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
}

void Watches::stop() {
    follows_.stop();
    notices_.stop();
}

// Only what is known already: a change of the place comes by itself.
void Watches::also(Places& places, Places::Told told) {
    places_ = &places;
    places_told_ = std::move(told);
}

json Watches::locate(const std::string& gpsi) {
    const auto phone = tracker_.state_of(gpsi);
    auto place =
        phone.has_value() ? phone->location.value("userLocation", json::object()) : json::object();
    return place.empty() ? locator_.locate(gpsi) : place;
}

json Watches::place_of(const Watch& watch) const {
    const auto phone = tracker_.state_of(watch.content.value("ueId", ""));
    return phone.has_value() ? phone->location.value("userLocation", watch.place) : watch.place;
}

void Watches::begin(Watch& watch) {
    watch.place = place_of(watch);
    if (watch.place.empty()) {
        watch.place = locator_.locate(watch.content.value("ueId", ""));
    }
    watch.told = watched(watch.content, watch.place, servers_.all()).state;
}

void Watches::changed() {
    if (telling_.exchange(true)) {
        return; // it is waiting and will see this change too
    }
    if (!notices_.try_post([this] {
            telling_ = false;
            tell();
        })) {
        telling_ = false;
    }
}

void Watches::tell() {
    if (places_ != nullptr) {
        places_->tell(
            [this](const std::string& gpsi) {
                const auto phone = tracker_.state_of(gpsi);
                return phone.has_value() ? phone->location.value("userLocation", json::object())
                                         : json::object();
            },
            [this](const std::string& uri, const json& body) { return send(uri, body); },
            places_told_);
    }
    const auto servers = servers_.all();
    for (const auto& [id, stored] : subscriptions_.all()) {
        const auto watch = watch_of(stored);
        if (watch.over(Clock::now())) {
            continue;
        }
        const auto now = watched(watch.content, place_of(watch), servers);
        if (now.state == watch.told) {
            continue;
        }
        // The YAML has no notification without a server: that all are gone is only remembered.
        const auto found = news(watch.content, watch.told, now, settings_.most_found);
        if (!found.empty() && !send(watch.content.at("notificationDestination").get<std::string>(),
                                    {{"subId", id},
                                     {"eventType", watch.content.at("easEventType")},
                                     {"discoveredEas", found}})) {
            continue; // the next change tries again
        }
        // It may have been changed or removed meanwhile.
        if (auto latest = subscriptions_.get(id); latest.has_value()) {
            (*latest)["told"] = now.state;
            subscriptions_.replace(id, std::move(*latest));
        }
    }
}

bool Watches::send(const std::string& uri, const json& body) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = uri;
    req.headers.emplace("content-type", "application/json");
    req.body = body.dump();
    const auto resp = phones_client_.send(req);
    if (!resp.has_value() || resp->status / 100 != 2) {
        spdlog::warn("ees: a notification was not taken: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return false;
    }
    return true;
}

void Watches::follow_soon() {
    if (settings_.nef_base.empty()) {
        return;
    }
    if (!follows_.try_post([this] {
            auto wanted = places_ != nullptr ? places_->phones() : std::set<std::string>{};
            for (const auto& [id, stored] : subscriptions_.all()) {
                const auto gpsi = stored.at("content").value("ueId", "");
                if (gpsi.starts_with("msisdn-") || gpsi.starts_with("extid-")) {
                    wanted.insert(gpsi);
                }
            }
            tracker_.follow(wanted);
        })) {
        spdlog::warn("ees: too much to ask the NEF for, it is done later");
    }
}

void Watches::expire() {
    bool gone = places_ != nullptr && places_->expire();
    for (const auto& [id, stored] : subscriptions_.all()) {
        if (watch_of(stored).over(Clock::now())) {
            gone = subscriptions_.remove(id) || gone;
        }
    }
    if (gone) {
        follow_soon();
    }
}

} // namespace ees
