#include "time_distribution.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::Response;

constexpr const char* kApi = "/3gpp-asti/v1/";
// CoverageArea 1, ASTIConfigReport 2, SupportReport 4 (table 5.22.5-1); the TSCTSF numbers them
// the same way (TS 29.565 table 6.3.8-1).
constexpr unsigned kFeatures = 0b1011;

Response not_found() {
    return sbi_core::http2::problem_response(
        404, "Not Found", "No such ASTI configuration", std::nullopt);
}

// What the AF is told of an error of the TSCTSF (4.4.24.3): its application error, if it has one.
Response refusal_of(const std::optional<sbi_core::http2::ClientResponse>& resp) {
    const auto problem = resp ? json::parse(resp->body, nullptr, false) : json();
    const auto cause = problem.is_object() ? problem.value("cause", std::string{}) : std::string{};
    if (resp && (resp->status == 400 || resp->status == 403 || resp->status == 404)) {
        const auto status = static_cast<int>(resp->status);
        return sbi_core::http2::problem_response(status,
                                                 status == 400   ? "Bad Request"
                                                 : status == 403 ? "Forbidden"
                                                                 : "Not Found",
                                                 "the time distribution is refused",
                                                 cause.empty() ? std::nullopt
                                                               : std::optional(cause));
    }
    spdlog::warn("nef: the TSCTSF did not do an ASTI request (status={})", resp ? resp->status : 0);
    return sbi_core::http2::problem_response(
        500, "Internal Server Error", "the time distribution is not available", "SYSTEM_FAILURE");
}

std::optional<Response> unusable(const json& wanted) {
    const auto wrong = [](const std::string& pointer, const std::string& why) {
        return sbi_core::http2::problem_response(
            400,
            "Bad Request",
            why,
            "OPTIONAL_IE_INCORRECT",
            {sbi_core::invalid_body_ie(json::json_pointer(pointer), why)});
    };
    if (wanted.contains("gpsis") == wanted.contains("exterGroupId")) {
        return wrong("/gpsis", "one of gpsis and exterGroupId must be present, and only one");
    }
    if (wanted.contains("coverageArea")) {
        const auto& area = wanted.at("coverageArea");
        for (const char* key : {"countries", "geographicalServiceArea"}) {
            if (area.contains(key)) {
                return wrong(std::string("/coverageArea/") + key,
                             "only tracking areas can be used");
            }
        }
        if (!area.contains("trackingAreaList")) {
            return wrong("/coverageArea/trackingAreaList", "missing");
        }
    }
    return std::nullopt;
}

std::string common_features(const std::string& asked) {
    const auto c = asked.empty() ? '0' : asked.back();
    const auto value = std::string_view("0123456789abcdef")
                           .find(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    const auto common = (value == std::string_view::npos ? 0 : value) & kFeatures;
    return std::string(1, "0123456789abcdef"[common]);
}

// The configuration as this NEF does it.
json kept(json wanted) {
    if (wanted.contains("suppFeat")) {
        wanted["suppFeat"] = common_features(wanted.at("suppFeat").get<std::string>());
    }
    wanted["asTimeDisParam"].erase("clkQltDetLvl"); // no feature NetTimeSyncStatus
    wanted["asTimeDisParam"].erase("clkQltAcptCri");
    return wanted;
}

} // namespace

TimeDistribution::TimeDistribution(const std::string& tsctsf_base,
                                   std::string self_base,
                                   AfDocumentStore& store,
                                   Send send,
                                   Notify notify)
    : base_(tsctsf_base + "/ntsctsf-asti/v1/configurations"), self_base_(std::move(self_base)),
      store_(store), send_(std::move(send)), notify_(std::move(notify)) {}

json TimeDistribution::at_tsctsf(const std::string& af_id,
                                 const std::string& id,
                                 const json& wanted) const {
    json out{{"asTimeDisParam", wanted.at("asTimeDisParam")},
             {"suppFeat", std::string(1, "0123456789abcdef"[kFeatures])}};
    if (wanted.contains("gpsis")) {
        out["gpsis"] = wanted.at("gpsis");
    } else {
        out["exterGrpId"] = wanted.at("exterGroupId");
    }
    if (wanted.contains("coverageArea")) {
        std::map<json, json> by_network; // PlmnId, and a Nid
        for (const auto& tai : wanted.at("coverageArea").at("trackingAreaList")) {
            auto network = tai.at("plmnId");
            if (tai.contains("nid")) {
                network["nid"] = tai.at("nid");
            }
            by_network.try_emplace(network, json::array()).first->second.push_back(tai.at("tac"));
        }
        for (const auto& [network, tacs] : by_network) {
            out["covReq"].push_back({{"servingNetwork", network}, {"tacList", tacs}});
        }
    }
    if (wanted.contains("astiNotifUri")) {
        out["astiNotifId"] = id;
        out["astiNotifUri"] = self_base_ + "/nnef-callback/v1/asti-notify/" +
                              sbi_core::uri::encode_path_segment(af_id) + "/" + id;
    }
    return out;
}

std::string TimeDistribution::post(const std::string& af_id,
                                   const std::string& id,
                                   const json& wanted,
                                   std::optional<Response>& refused) {
    const auto resp = send_("POST", base_, at_tsctsf(af_id, id, wanted).dump());
    const auto location = resp && resp->status == 201 ? resp->headers.find("location")
                                                      : decltype(resp->headers.end()){};
    if (!resp || resp->status != 201 || location == resp->headers.end()) {
        refused = refusal_of(resp);
        return {};
    }
    return base_ + location->second.substr(location->second.rfind('/'));
}

Response
TimeDistribution::create(const std::string& af_id, const std::string& id, const json& wanted) {
    auto refused = unusable(wanted);
    if (!refused) {
        const auto resource = kept(wanted);
        store_.put(af_id, id, resource); // the notifications may come before the answer
        const auto url = post(af_id, id, wanted, refused);
        if (!refused) {
            const std::lock_guard lock(mutex_);
            given_[id] = url;
            auto resp = Response::json(201, resource.dump());
            resp.headers.emplace("location", self_base_ + kApi + af_id + "/configurations/" + id);
            return resp;
        }
    }
    store_.remove(af_id, id);
    return *refused;
}

Response
TimeDistribution::replace(const std::string& af_id, const std::string& id, const json& wanted) {
    const auto before = store_.get(af_id, id);
    if (!before) {
        return not_found();
    }
    if (const auto refused = unusable(wanted)) {
        return *refused;
    }
    std::string url;
    {
        const std::lock_guard lock(mutex_);
        const auto found = given_.find(id);
        url = found == given_.end() ? "" : found->second;
    }
    const auto resource = kept(wanted);
    store_.put(af_id, id, resource);
    const auto resp =
        url.empty() ? std::nullopt : send_("PUT", url, at_tsctsf(af_id, id, wanted).dump());
    std::optional<Response> refused;
    if (url.empty() || (resp && resp->status == 404)) {
        // Its stop time came, or the TSCTSF started again: a new one.
        url = post(af_id, id, wanted, refused);
    } else if (!resp || resp->status >= 300) {
        refused = refusal_of(resp);
    }
    if (refused) {
        store_.put(af_id, id, *before);
        return *refused;
    }
    {
        const std::lock_guard lock(mutex_);
        given_[id] = url;
    }
    return Response::json(200, resource.dump());
}

Response TimeDistribution::remove(const std::string& af_id, const std::string& id) {
    if (!store_.get(af_id, id)) {
        return not_found();
    }
    std::string url;
    {
        const std::lock_guard lock(mutex_);
        const auto found = given_.find(id);
        url = found == given_.end() ? "" : found->second;
    }
    if (!url.empty()) {
        const auto resp = send_("DELETE", url, "");
        if (!resp || (resp->status >= 300 && resp->status != 404)) {
            return refusal_of(resp);
        }
    }
    store_.remove(af_id, id);
    {
        const std::lock_guard lock(mutex_);
        given_.erase(id);
    }
    Response resp;
    resp.status = 204;
    return resp;
}

Response TimeDistribution::status(const json& request) {
    const auto resp =
        send_("POST", base_ + "/retrieve", json{{"gpsis", request.at("gpsis")}}.dump());
    const auto answer = resp ? json::parse(resp->body, nullptr, false) : json();
    if (!resp || resp->status != 200 || !answer.is_object()) {
        return refusal_of(resp);
    }
    json out = json::object();
    if (answer.contains("activeUes")) {
        out["activeUes"] = answer.at("activeUes");
    }
    if (answer.contains("inactiveGpsis")) {
        out["inactiveUes"] = answer.at("inactiveGpsis");
    }
    return Response::json(200, out.dump());
}

Response TimeDistribution::notified(const std::string& af_id,
                                    const std::string& id,
                                    const json& notification) {
    const auto wanted = store_.get(af_id, id);
    if (!wanted || !wanted->contains("astiNotifUri")) {
        return not_found();
    }
    json states = json::array();
    for (const auto& state : notification.at("stateConfigs")) {
        if (state.contains("gpsi")) { // a member of the group without one has no name for the AF
            states.push_back({{"gpsi", state.at("gpsi")}, {"event", state.at("event")}});
        }
    }
    if (!states.empty()) {
        notify_(af_id,
                wanted->at("astiNotifUri").get<std::string>(),
                {{"astiNotifId", wanted->value("astiNotifId", std::string{})},
                 {"stateConfigs", std::move(states)}});
    }
    Response resp;
    resp.status = 204;
    return resp;
}

} // namespace nef
