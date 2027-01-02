#include "positioning.hpp"

#include "sbi_core/service_roots.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace amf {

using nlohmann::json;

Position ask_lmf(sbi_core::http2::Client& client,
                 const std::string& nrf_base,
                 const std::string& amf_instance_id,
                 const std::string& supi,
                 const json& request,
                 const json& location,
                 std::optional<std::chrono::system_clock::time_point> since) {
    if (request.contains("ldrType") || request.at("lcsLocation") == "DEFERRED_LOCATION" ||
        request.at("lcsLocation") == "NOTIFICATION_VERIFICATION_ONLY") {
        return {.status = 501,
                .body = nullptr,
                .cause = {},
                .detail = "only one position now, and nothing that the phone has to be asked"};
    }
    const auto lmfs = sbi_core::nrf::service_roots(client, nrf_base, "AMF", "LMF", "nlmf-loc");
    if (lmfs.empty()) {
        spdlog::warn("amf: no position: the NRF names no LMF");
        return {.status = 504,
                .body = nullptr,
                .cause = "PEER_NOT_RESPONDING",
                .detail = "there is no LMF"};
    }
    json ask{{"externalClientType", request.at("lcsClientType")},
             {"amfId", amf_instance_id},
             {"supi", supi},
             {"ncgi", location.at("ncgi")}};
    for (const auto& [from, to] : {std::pair{"gpsi", "gpsi"},
                                   {"priority", "priority"},
                                   {"lcsQoS", "locationQoS"},
                                   {"velocityRequested", "velocityRequested"},
                                   {"lcsServiceType", "lcsServiceType"}}) {
        if (request.contains(from)) {
            ask[to] = request.at(from);
        }
    }
    json shapes = request.value("additionalLcsSuppGADShapes", json::array());
    if (request.contains("lcsSupportedGADShapes")) {
        shapes.insert(shapes.begin(), request.at("lcsSupportedGADShapes"));
    }
    if (!shapes.empty()) {
        ask["supportedGADShapes"] = std::move(shapes);
    }
    sbi_core::http2::ClientRequest post;
    post.method = "POST";
    post.url = lmfs.front() + "/nlmf-loc/v1/determine-location";
    post.headers.emplace("content-type", "application/json");
    post.body = ask.dump();
    const auto answer = client.send(post);
    if (!answer.has_value()) {
        spdlog::warn("amf: the LMF does not answer: {}", answer.error());
        return {.status = 504,
                .body = nullptr,
                .cause = "PEER_NOT_RESPONDING",
                .detail = "the LMF does not answer"};
    }
    const auto found = json::parse(answer->body, nullptr, false);
    if (answer->status != 200 || !found.is_object() || !found.contains("locationEstimate")) {
        const auto text = [&found](const char* name) {
            return found.is_object() ? found.value(name, "") : std::string();
        };
        const bool refused = answer->status == 403;
        return {.status = refused ? 403 : 500,
                .body = nullptr,
                .cause = refused ? "POSITIONING_DENIED" : "POSITIONING_FAILED",
                .detail = text("detail").empty() ? "the LMF has no position" : text("detail")};
    }
    json out;
    for (const char* name : {"locationEstimate",
                             "accuracyFulfilmentIndicator",
                             "ageOfLocationEstimate",
                             "timestampOfLocationEstimate",
                             "positioningDataList",
                             "ncgi",
                             "servingLMFIdentification"}) {
        if (found.contains(name)) {
            out[name] = found.at(name);
        }
    }
    if (since) { // the position is as old as what this AMF knows of the cell; in minutes
        out["ageOfLocationEstimate"] =
            std::clamp<std::int64_t>(std::chrono::duration_cast<std::chrono::minutes>(
                                         std::chrono::system_clock::now() - *since)
                                         .count(),
                                     0,
                                     32767);
    }
    return {.status = 200, .body = std::move(out), .cause = {}, .detail = {}};
}

json location_info(const json& request, const json& location) {
    json out = json::object();
    if (location.is_null()) {
        return out;
    }
    if (request.value("req5gsLoc", false) || request.value("reqCurrentLoc", false)) {
        out["location"] = {{"nrLocation", location}};
        if (request.value("reqCurrentLoc", false)) {
            out["currentLoc"] = false; // the last one known: the phone is not paged for it
        }
    }
    if (request.value("reqRatType", false)) {
        out["ratType"] = "NR";
    }
    return out;
}

} // namespace amf
