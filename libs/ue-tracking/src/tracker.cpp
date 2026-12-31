#include "ue_tracking/tracker.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <utility>

namespace ue_tracking {

using nlohmann::json;

namespace {

constexpr const char* kApi = "/3gpp-monitoring-event/v1/";
constexpr const char* kLocation = "LOCATION_REPORTING";
// ADR-1065: a subscription that the customer no longer agrees to, until the NEF has deleted it.
constexpr const char* kRevoked = "revoked";
constexpr std::array kTypes{kLocation, "LOSS_OF_CONNECTIVITY", "UE_REACHABILITY"};

} // namespace

bool apply_reports(UeState& state, const json& notification, const std::string& now) {
    bool changed = false;
    for (const auto& report : notification.value("monitoringEventReports", json::array())) {
        const auto type = report.value("monitoringType", std::string{});
        if (type == kLocation && report.contains("locationInfo")) {
            state.location = report.at("locationInfo");
            changed = true;
        } else if (type == "LOSS_OF_CONNECTIVITY" || type == "UE_REACHABILITY") {
            state.status = type;
            state.status_time = report.value("eventTime", now);
            changed = true;
        }
    }
    return changed;
}

void take_revocation(json& subscription) {
    subscription["supportedFeatures"] = "4000000"; // TS 29.122 5.3.4, feature 27
    subscription["revocationNotifUri"] = subscription.at("notificationDestination");
}

Tracker::Tracker(sbi_core::http2::Client& client,
                 std::string nef_base,
                 const std::string& nrf_base,
                 std::string own_id,
                 std::string callback_base,
                 nf_config::StateMap& state,
                 Changed changed)
    : client_(client),
      oauth_(client_, nrf_base + "/oauth2/token", own_id, "3gpp-monitoring-event", "NEF"),
      nef_base_(std::move(nef_base)), own_id_(std::move(own_id)),
      callback_base_(std::move(callback_base)), stored_(state), changed_(std::move(changed)) {
    for (const auto& [gpsi, text] : stored_.load()) {
        const auto kept = json::parse(text);
        Followed followed;
        followed.subscriptions = kept.at("subscriptions").get<std::map<std::string, std::string>>();
        if (kept.contains("until")) {
            followed.until = sbi_core::parse_rfc3339(kept.at("until").get<std::string>());
        }
        followed.state = {.location = kept.at("location"),
                          .status = kept.at("status").get<std::string>(),
                          .status_time = kept.at("statusTime").get<std::string>()};
        ues_.emplace(gpsi, std::move(followed));
    }
}

void Tracker::store(const std::string& gpsi, const Followed& followed) {
    json kept{{"subscriptions", followed.subscriptions},
              {"location", followed.state.location},
              {"status", followed.state.status},
              {"statusTime", followed.state.status_time}};
    if (followed.until.has_value()) {
        kept["until"] = sbi_core::format_rfc3339(*followed.until);
    }
    stored_.put(gpsi, kept.dump());
}

bool Tracker::subscribe(const std::string& gpsi, const std::string& type) {
    json body{{"notificationDestination",
               callback_base_ + "/" + sbi_core::uri::encode_path_segment(gpsi)},
              {"monitoringType", type}};
    if (gpsi.starts_with("msisdn-")) {
        body["msisdn"] = gpsi.substr(7);
    } else if (gpsi.starts_with("extid-")) {
        body["externalId"] = gpsi.substr(6);
    }
    if (type == kLocation) {
        body["locationType"] = "CURRENT_LOCATION";
        take_revocation(body);
    } else if (type == "UE_REACHABILITY") {
        body["reachabilityType"] = "DATA";
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = nef_base_ + kApi + sbi_core::uri::encode_path_segment(own_id_) + "/subscriptions";
    req.headers.emplace("content-type", "application/json");
    req.body = body.dump();
    sbi_core::http2::ClientResponse resp;
    if (!send(std::move(req), resp)) {
        return false;
    }
    const auto place = resp.headers.find("location");
    if (resp.status != 201 || place == resp.headers.end()) {
        spdlog::warn(
            "tracking: the NEF does not follow {} of {}: HTTP {}", type, gpsi, resp.status);
        return false;
    }
    const auto& location = place->second;
    const auto answer = json::parse(resp.body, nullptr, /*allow_exceptions=*/false);
    bool known = false;
    {
        const std::lock_guard lock(mutex_);
        auto& followed = ues_[gpsi];
        followed.subscriptions[type] = location.starts_with("/") ? nef_base_ + location : location;
        if (answer.is_object()) {
            if (const auto until =
                    sbi_core::parse_rfc3339(answer.value("monitorExpireTime", std::string{}))) {
                followed.until = std::min(*until, followed.until.value_or(*until));
            }
            if (answer.contains("monitoringEventReport")) { // it is there at once
                known = apply_reports(
                    followed.state,
                    {{"monitoringEventReports", json::array({answer.at("monitoringEventReport")})}},
                    sbi_core::format_rfc3339(Clock::now()));
            }
        }
        store(gpsi, followed);
    }
    if (known) {
        changed_(gpsi);
    }
    return true;
}

bool Tracker::unsubscribe(const std::string& uri) {
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = uri;
    sbi_core::http2::ClientResponse resp;
    return send(std::move(req), resp) &&
           (resp.status == 204 || resp.status == 200 || resp.status == 404);
}

bool Tracker::send(sbi_core::http2::ClientRequest req, sbi_core::http2::ClientResponse& out) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("tracking: no token for the NEF: {}", token.error());
        return false;
    }
    req.headers.emplace("authorization", "Bearer " + *token);
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        spdlog::warn("tracking: no answer of the NEF: {}", resp.error());
        return false;
    }
    out = std::move(*resp);
    return true;
}

bool Tracker::follow(const std::set<std::string>& wanted) {
    const std::lock_guard one_at_a_time(following_);
    std::map<std::string, std::map<std::string, std::string>> have;
    {
        const std::lock_guard lock(mutex_);
        for (auto& [gpsi, followed] : ues_) {
            if (followed.until.has_value() && *followed.until <= Clock::now()) {
                followed.subscriptions.clear(); // the NEF has ended them
                followed.until.reset();
            }
            have[gpsi] = followed.subscriptions;
        }
    }
    bool done = true;
    for (const auto& gpsi : wanted) {
        if (const auto revoked = have[gpsi].find(kRevoked); revoked != have[gpsi].end()) {
            if (!unsubscribe(revoked->second)) {
                done = false;
                continue;
            }
            const std::lock_guard lock(mutex_);
            auto& followed = ues_[gpsi];
            followed.subscriptions.erase(kRevoked);
            store(gpsi, followed);
        }
        for (const std::string type : kTypes) {
            if (!have[gpsi].contains(type)) {
                done = subscribe(gpsi, type) && done;
            }
        }
    }
    for (const auto& [gpsi, subscriptions] : have) {
        if (wanted.contains(gpsi)) {
            continue;
        }
        bool ended = true;
        for (const auto& [type, uri] : subscriptions) {
            ended = unsubscribe(uri) && ended;
        }
        done = done && ended;
        if (ended) {
            const std::lock_guard lock(mutex_);
            ues_.erase(gpsi);
            stored_.remove(gpsi);
        }
    }
    return done;
}

bool Tracker::notified(const std::string& gpsi, const json& notification) {
    bool changed = false;
    {
        const std::lock_guard lock(mutex_);
        const auto it = ues_.find(gpsi);
        if (it == ues_.end()) {
            return false;
        }
        changed =
            apply_reports(it->second.state, notification, sbi_core::format_rfc3339(Clock::now()));
        if (notification.contains("consentsRevoked")) {
            auto& [subscriptions, until, state] = it->second;
            if (auto location = subscriptions.extract(kLocation)) {
                location.key() = kRevoked;
                subscriptions.insert(std::move(location));
            }
            state.location = json::object(); // it is not used any more
            changed = true;
        }
        if (changed) {
            store(gpsi, it->second);
        }
    }
    if (changed) {
        changed_(gpsi);
    }
    return true;
}

std::optional<UeState> Tracker::state_of(const std::string& gpsi) const {
    const std::lock_guard lock(mutex_);
    const auto it = ues_.find(gpsi);
    return it == ues_.end() ? std::nullopt : std::optional(it->second.state);
}

std::map<std::string, UeState> Tracker::all() const {
    const std::lock_guard lock(mutex_);
    std::map<std::string, UeState> out;
    for (const auto& [gpsi, followed] : ues_) {
        out.emplace(gpsi, followed.state);
    }
    return out;
}

} // namespace ue_tracking
