#include "clients.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <stdexcept>

namespace gmlc {

using nlohmann::json;

namespace {

bool valid(const json& holder, WallTime now) {
    const auto period = holder.value("validTimePeriod", json::object());
    const auto time = [&](const char* name) -> std::optional<WallTime> {
        const auto text = period.value(name, json());
        return text.is_string() ? sbi_core::parse_rfc3339(text.get<std::string>()) : std::nullopt;
    };
    const auto from = time("startTime");
    const auto until = time("endTime");
    return (!from || *from <= now) && (!until || now < *until);
}

// One of the unrelated classes of TS 29.503.
bool agrees(const json& one, const json& request) {
    if (one.value("privacyCheckRelatedAction", "") != "LOCATION_ALLOWED_WITHOUT_NOTIFICATION" ||
        !one.value("allowedGeographicArea", json::array()).empty()) {
        return false;
    }
    if (const auto word = one.value("codeWordInd", ""); !word.empty()) {
        const auto words = one.value("codeWordList", json::array());
        return word == "CODEWORD_CHECK_IN_GMLC" && request.contains("codeWord") &&
               std::ranges::find(words, request.at("codeWord")) != words.end();
    }
    return true;
}

} // namespace

Clients::Clients(const std::vector<json>& rows) {
    for (const auto& row : rows) {
        Client one{.kind = row.at("kind").get<std::string>(),
                   .allowed = row.at("allowed").get<bool>(),
                   .finest_m = std::nullopt,
                   .per_minute = std::nullopt,
                   .valid_until = std::nullopt};
        if (const auto v = row.value("finest_m", json()); v.is_number()) {
            one.finest_m = v.get<double>();
        }
        if (const auto v = row.value("per_minute", json()); v.is_number()) {
            one.per_minute = v.get<std::size_t>();
        }
        if (const auto v = row.value("valid_until", json()); v.is_string()) {
            one.valid_until = sbi_core::parse_rfc3339(v.get<std::string>());
            if (!one.valid_until) {
                throw std::runtime_error("valid_until is no time: " + v.dump());
            }
        }
        clients_.emplace(row.at("client").get<std::string>(), std::move(one));
    }
}

const Client* Clients::of(const std::string& id) const {
    const auto it = clients_.find(id);
    return it == clients_.end() ? nullptr : &it->second;
}

std::string client_of(const json& request) {
    for (const char* name : {"afId", "externalClientIdentification"}) {
        if (const auto it = request.find(name); it != request.end() && it->is_string()) {
            return it->get<std::string>();
        }
    }
    return {};
}

std::optional<std::string>
refused_client(const Client* client, const std::string& kind, bool unknown_may, WallTime now) {
    if (kind == "LAWFUL_INTERCEPT_SERVICES") {
        // Never here, where operators see each request: TS 33.127 has interfaces of its own.
        return "POSITIONING_DENIED";
    }
    if (client == nullptr) {
        // Nobody becomes an emergency service or one of ours by saying so.
        return unknown_may && kind == "VALUE_ADDED_SERVICES"
                   ? std::nullopt
                   : std::optional<std::string>("UNKOWN_EXTERNAL_CLIENT_OR_AF"); // as it is spelt
    }
    if (!client->allowed || client->kind != kind ||
        (client->valid_until && now >= *client->valid_until)) {
        return "POSITIONING_DENIED";
    }
    return std::nullopt;
}

bool subscriber_agrees(const json& privacy,
                       const std::string& client,
                       const json& request,
                       bool without_data,
                       WallTime now) {
    const auto kind = request.value("externalClientType", "");
    if (kind == "EMERGENCY_SERVICES") {
        return true;
    }
    if (!privacy.is_object() || privacy.empty()) {
        return without_data;
    }
    const auto lpi = privacy.value("lpi", json::object());
    const bool lpi_counts = !lpi.empty() && valid(lpi, now);
    if (lpi_counts && lpi.value("locationPrivacyInd", "") != "LOCATION_ALLOWED") {
        return false;
    }
    static const std::map<std::string, std::string> kOurs{
        {"PLMN_OPERATOR_OM", "OM_IN_HPLMN"},
        {"PLMN_OPERATOR_BROADCAST_SERVICES", "BROADCAST_SERVICE"},
        {"PLMN_OPERATOR_ANONYMOUS_STATISTICS", "ANONYMOUS_LOCATION_SERVICE"},
        {"PLMN_OPERATOR_SERVICES", "SPECIFIC_SERVICE"},
        {"PLMN_OPERATOR_TARGET_MS_SERVICE_SUPPORT", "SPECIFIC_SERVICE"}};
    if (const auto ours = kOurs.find(kind); ours != kOurs.end()) {
        for (const auto& one : privacy.value("plmnOperatorClasses", json::array())) {
            const auto ids = one.value("lcsClientIds", json::array());
            if (one.value("lcsClientClass", "") == ours->second &&
                std::ranges::find(ids, json(client)) != ids.end()) {
                return true;
            }
        }
    }
    if (!privacy.contains("unrelatedClass")) {
        return lpi_counts;
    }
    // What is said of this client counts before what is said of its service, and that before the
    // rest.
    const auto& unrelated = privacy.at("unrelatedClass");
    for (const auto& one : unrelated.value("externalUnrelatedClass", json::object())
                               .value("afExternals", json::array())) {
        if (!client.empty() && one.value("afId", "") == client && valid(one, now)) {
            return agrees(one, request);
        }
    }
    for (const auto& one : unrelated.value("serviceTypeUnrelatedClasses", json::array())) {
        if (request.contains("lcsServiceType") &&
            one.value("serviceType", json()) == request.at("lcsServiceType") && valid(one, now)) {
            return agrees(one, request);
        }
    }
    const auto rest = unrelated.value("defaultUnrelatedClass", json::object());
    return valid(rest, now) && agrees(rest, request);
}

bool Pace::take(const std::string& client, std::size_t per_minute, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    auto& last = last_[client];
    while (!last.empty() && now - last.front() >= std::chrono::minutes(1)) {
        last.pop_front();
    }
    if (last.size() >= per_minute) {
        return false;
    }
    last.push_back(now);
    return true;
}

void make_coarse(json& area, double finest_m) {
    const auto at = area.find("point");
    if (at == area.end()) {
        return;
    }
    constexpr double kMetresOfADegree = 111'320.0;
    const auto to_grid = [](double value, double step) { return std::round(value / step) * step; };
    const double lat_step = finest_m / kMetresOfADegree;
    const double lat = std::clamp(to_grid(at->at("lat").get<double>(), lat_step), -90.0, 90.0);
    // Near a pole a degree of longitude is short; there the step has an end.
    const double lon_step =
        std::min(lat_step / std::max(std::cos(lat * std::numbers::pi / 180.0), 0.001), 360.0);
    const double lon = std::clamp(to_grid(at->at("lon").get<double>(), lon_step), -180.0, 180.0);
    *at = {{"lat", lat}, {"lon", lon}};
    const double moved = finest_m * std::numbers::sqrt2 / 2.0;
    area["shape"] = "POINT_UNCERTAINTY_CIRCLE";
    area["uncertainty"] = std::max(finest_m, area.value("uncertainty", 0.0) + moved);
}

} // namespace gmlc
