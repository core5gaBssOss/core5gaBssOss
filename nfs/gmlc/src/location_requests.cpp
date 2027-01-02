#include "location_requests.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/service_roots.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

namespace gmlc {

using nlohmann::json;

namespace {

Located refused(const char* cause, std::string detail) {
    return {.status = 403, .body = nullptr, .cause = cause, .detail = std::move(detail)};
}

Located no_answer(const std::string& who) {
    return {.status = 504,
            .body = nullptr,
            .cause = "PEER_NOT_RESPONDING",
            .detail = who + " does not answer"};
}

} // namespace

sbi_core::http2::ClientResponse LocationRequests::get(const std::string& url) {
    sbi_core::http2::ClientRequest request;
    request.method = "GET";
    request.url = url;
    auto got = client_.send(request);
    if (!got.has_value()) {
        spdlog::warn("gmlc: no answer: {}", got.error());
        return {}; // status 0
    }
    return std::move(*got);
}

Located LocationRequests::find(const json& request, std::string& subscriber) {
    const auto now = std::chrono::system_clock::now();
    const auto id = client_of(request);
    const auto kind = request.at("externalClientType").get<std::string>();
    const auto clients = clients_();
    const auto* const client = clients->of(id);
    subscriber = request.value("supi", request.value("gpsi", ""));
    if (const auto cause = refused_client(client, kind, settings_.unknown_clients_may, now)) {
        return refused(cause->c_str(), "this client may not locate phones");
    }
    if (client != nullptr && client->per_minute &&
        !pace_.take(id, *client->per_minute, Pace::Clock::now())) {
        return {.status = 429,
                .body = nullptr,
                .cause = "NF_CONGESTION_RISK",
                .detail = "this client asks too often"};
    }
    if (request.contains("ldrType")) {
        return {.status = 501,
                .body = nullptr,
                .cause = "UNSUPPORTED_EVENT_TYPE",
                .detail = "only one position now, no later or repeated ones"};
    }
    if (subscriber.empty()) {
        return refused("UNKNOWN_UE_IDENTIFIER", "one phone must be named, with supi or gpsi");
    }

    const auto udms =
        sbi_core::nrf::service_roots(client_, settings_.nrf_base, "GMLC", "UDM", "nudm-sdm");
    if (udms.empty()) {
        return no_answer("the UDM");
    }
    const auto& udm = udms.front();
    auto supi = request.value("supi", "");
    if (supi.empty()) {
        const auto got = get(udm + "/nudm-sdm/v2/" + subscriber + "/id-translation-result");
        if (got.status == 404) {
            return refused("UNKNOWN_UE_IDENTIFIER", "no subscriber has this number");
        }
        const auto found = json::parse(got.body, nullptr, false);
        if (got.status != 200 || !found.is_object() || !found.contains("supi")) {
            return no_answer("the UDM");
        }
        supi = found.at("supi").get<std::string>();
    }

    const auto got = get(udm + "/nudm-sdm/v2/" + supi + "/lcs-privacy-data");
    const auto privacy = got.status == 200 ? json::parse(got.body, nullptr, false) : json();
    if ((got.status != 200 && got.status != 404) || privacy.is_discarded()) {
        return no_answer("the UDM"); // what is not known is not a yes
    }
    if (!subscriber_agrees(privacy, id, request, settings_.without_privacy_data, now)) {
        return refused("POSITIONING_DENIED", "the subscriber has not agreed");
    }

    const auto serving = get(udm + "/nudm-uecm/v1/" + supi + "/registrations/amf-3gpp-access");
    if (serving.status == 404) {
        return refused("DETACHED_USER", "the phone is not registered");
    }
    const auto registration = json::parse(serving.body, nullptr, false);
    if (serving.status != 200 || !registration.is_object()) {
        return no_answer("the UDM");
    }
    if (registration.value("purgeFlag", false)) {
        return refused("DETACHED_USER", "the phone is not registered");
    }
    const auto amfs = sbi_core::nrf::service_roots(client_,
                                                   settings_.nrf_base,
                                                   "GMLC",
                                                   "AMF",
                                                   "namf-loc",
                                                   registration.value("amfInstanceId", ""));
    if (amfs.empty()) {
        return no_answer("the AMF of the phone");
    }

    // RequestPosInfo of TS 29.518 6.4.6.2.2.
    const auto type = request.value("locationTypeRequested", "CURRENT_LOCATION");
    json ask{{"lcsClientType", kind},
             {"lcsLocation", type == "INITIAL_LOCATION" ? "CURRENT_LOCATION" : type},
             {"supi", supi}};
    for (const auto& [from, to] : {std::pair{"gpsi", "gpsi"},
                                   {"priority", "priority"},
                                   {"locationQoS", "lcsQoS"},
                                   {"velocityRequested", "velocityRequested"},
                                   {"lcsServiceType", "lcsServiceType"}}) {
        if (request.contains(from)) {
            ask[to] = request.at(from);
        }
    }
    if (const auto shapes = request.value("supportedGADShapes", json::array()); !shapes.empty()) {
        ask["lcsSupportedGADShapes"] = shapes.front();
        if (shapes.size() > 1) {
            ask["additionalLcsSuppGADShapes"] = json(shapes.begin() + 1, shapes.end());
        }
    }
    sbi_core::http2::ClientRequest post;
    post.method = "POST";
    post.url = amfs.front() + "/namf-loc/v1/" + supi + "/provide-pos-info";
    post.headers.emplace("content-type", "application/json");
    post.body = ask.dump();
    const auto answer = client_.send(post);
    if (!answer.has_value()) {
        return no_answer("the AMF of the phone");
    }
    auto position = json::parse(answer->body, nullptr, false);
    if (answer->status == 404) {
        return refused("DETACHED_USER", "the phone is not registered");
    }
    if (answer->status == 403 || answer->status == 504) {
        const auto cause = position.is_object() ? position.value("cause", "") : std::string();
        return {.status = static_cast<int>(answer->status),
                .body = nullptr,
                .cause = !cause.empty()          ? cause
                         : answer->status == 403 ? "POSITIONING_DENIED"
                                                 : "PEER_NOT_RESPONDING",
                .detail = "the AMF of the phone refused" +
                          (position.is_object() && position.contains("detail")
                               ? ": " + position.value("detail", "")
                               : std::string())};
    }
    if (answer->status != 200 || !position.is_object() || !position.contains("locationEstimate")) {
        const auto why = position.is_object() ? position.value("detail", "") : std::string();
        return {.status = 500,
                .body = nullptr,
                .cause = "POSITIONING_FAILED",
                .detail = why.empty() ? "the network has no position" : why};
    }

    json out{{"supi", supi}};
    if (request.contains("gpsi")) { // asked with a number: the SIM identity stays in the network
        out = {{"gpsi", request.at("gpsi")}};
    }
    const bool coarse = client != nullptr && client->finest_m.has_value();
    for (const char* name : {"locationEstimate",
                             "ageOfLocationEstimate",
                             "timestampOfLocationEstimate",
                             "positioningDataList",
                             "accuracyFulfilmentIndicator"}) {
        if (position.contains(name)) {
            out[name] = position.at(name);
        }
    }
    if (coarse) {
        make_coarse(out.at("locationEstimate"), *client->finest_m);
        const auto qos = request.value("locationQoS", json::object());
        if (qos.contains("hAccuracy")) {
            const bool good = out.at("locationEstimate").value("uncertainty", 0.0) <=
                              qos.at("hAccuracy").get<double>();
            if (!good && qos.value("lcsQosClass", "") == "ASSURED") {
                return refused("POSITIONING_DENIED", "this client may not get it so exactly");
            }
            out["accuracyFulfilmentIndicator"] =
                good ? "REQUESTED_ACCURACY_FULFILLED" : "REQUESTED_ACCURACY_NOT_FULFILLED";
        }
    }
    return {.status = 200, .body = std::move(out), .cause = {}, .detail = {}};
}

Located LocationRequests::handle(const json& request) {
    json row{{"at", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
             {"id", sbi_core::generate_uuid_v4()},
             {"client", client_of(request).substr(0, 100)}};
    std::string subscriber;
    Located out;
    try {
        out = find(request, subscriber);
    } catch (const std::exception& e) { // an answer of another function that is not what it says
        spdlog::error("gmlc: {}", e.what());
        out = {.status = 500,
               .body = nullptr,
               .cause = "POSITIONING_FAILED",
               .detail = "an answer could not be read"};
    }
    row["subscriber"] = subscriber.substr(0, 200);
    row["result"] = out.status == 200                        ? "located"
                    : out.status == 403 || out.status == 429 ? "refused"
                                                             : "failed";
    if (out.status == 200) {
        const auto& area = out.body.at("locationEstimate");
        if (area.contains("point")) {
            row["latitude"] = area.at("point").at("lat");
            row["longitude"] = area.at("point").at("lon");
        }
        if (area.contains("uncertainty")) {
            row["uncertainty_m"] = area.at("uncertainty");
        }
        if (const auto how = out.body.value("positioningDataList", json::array()); !how.empty()) {
            row["method"] = how.front().at("method");
        }
        if (out.body.contains("ageOfLocationEstimate")) {
            row["age_minutes"] = out.body.at("ageOfLocationEstimate");
        }
    } else {
        row["cause"] = out.cause;
    }
    log_(std::move(row));
    return out;
}

} // namespace gmlc
