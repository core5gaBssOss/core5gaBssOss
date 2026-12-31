#include "ue_tracking/locator.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <utility>

#include "ue_tracking/tracker.hpp"

namespace ue_tracking {

using nlohmann::json;

namespace {

constexpr auto kPatience = std::chrono::seconds(3);

} // namespace

Locator::Locator(Settings settings, const sbi_core::http2::TlsConfig& tls)
    : settings_(std::move(settings)), client_(tls), token_(client_,
                                                           settings_.nrf_base + "/oauth2/token",
                                                           settings_.own_id,
                                                           "3gpp-monitoring-event",
                                                           "NEF") {
    client_.set_timeouts(kPatience, kPatience);
}

json Locator::locate(const std::string& gpsi) {
    auto place = json::object();
    if (gpsi.empty() || settings_.nef_base.empty()) {
        return place;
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
    take_revocation(wanted);
    const auto token = token_.get_bearer_token();
    if (!token.has_value()) {
        spdlog::warn("{}: no token for the NEF: {}", settings_.log_name, token.error());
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
        return client_.send(req);
    };
    const auto resp =
        call("POST",
             settings_.nef_base + "/3gpp-monitoring-event/v1/" +
                 sbi_core::uri::encode_path_segment(settings_.own_id) + "/subscriptions",
             wanted.dump());
    if (!resp.has_value() || (resp->status != 200 && resp->status != 201)) {
        spdlog::warn("{}: the NEF does not say where a phone is: {}",
                     settings_.log_name,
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
            spdlog::warn("{}: a subscription stays at the NEF", settings_.log_name);
        }
    }
    return place;
}

} // namespace ue_tracking
