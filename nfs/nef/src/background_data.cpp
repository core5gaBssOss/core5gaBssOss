#include "background_data.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <utility>

namespace nef {
namespace {

using nlohmann::json;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::Response;
using sbi_core::uri::encode_path_segment;

constexpr const char* kNegotiations = "/3gpp-bdt/v1/";
constexpr const char* kApplied = "/3gpp-applying-bdt-policy/v1/";

Response not_found(const char* what) {
    return sbi_core::http2::problem_response(404, "Not Found", what, "SUBSCRIPTION_NOT_FOUND");
}

// What the AF is told of an error of the PCF, the UDM or the UDR.
Response refusal_of(const char* who, const std::optional<ClientResponse>& resp) {
    const auto problem = resp ? json::parse(resp->body, nullptr, false) : json();
    const auto text = [&](const char* name) {
        const auto it = problem.is_object() ? problem.find(name) : problem.end();
        return problem.is_object() && it != problem.end() && it->is_string()
                   ? it->get<std::string>()
                   : std::string{};
    };
    if (resp && (resp->status == 400 || resp->status == 403 || resp->status == 404)) {
        const auto status = static_cast<int>(resp->status);
        const auto cause = text("cause");
        const auto detail = text("detail");
        return sbi_core::http2::problem_response(status,
                                                 status == 400   ? "Bad Request"
                                                 : status == 403 ? "Forbidden"
                                                                 : "Not Found",
                                                 detail.empty() ? "refused" : detail,
                                                 cause.empty() ? std::nullopt
                                                               : std::optional(cause));
    }
    spdlog::warn("nef: the {} did not do a background data request (status={})",
                 who,
                 resp ? resp->status : 0);
    return sbi_core::http2::problem_response(500,
                                             "Internal Server Error",
                                             "background data transfer is not available",
                                             "SYSTEM_FAILURE");
}

bool good(const std::optional<ClientResponse>& resp) {
    return resp && resp->status >= 200 && resp->status < 300;
}

// BitRate of TS 29.571, as "10.5 Mbps", to the bits per second of TS 29.122.
std::optional<std::int64_t> bits_per_second(const json& rate) {
    const auto text = rate.is_string() ? rate.get<std::string>() : std::string{};
    double number = 0;
    const auto read = std::from_chars(text.data(), text.data() + text.size(), number);
    const std::string unit(read.ptr, text.data() + text.size());
    double factor = 1;
    for (const auto* known : {" bps", " Kbps", " Mbps", " Gbps", " Tbps"}) {
        if (unit == known && read.ec == std::errc{} && number >= 0 && number * factor < 9e18) {
            return std::llround(number * factor);
        }
        factor *= 1000;
    }
    return std::nullopt;
}

} // namespace

std::optional<std::string> BackgroundData::resource_of(const std::string& id) {
    const std::lock_guard lock(mutex_);
    const auto it = at_pcf_.find(id);
    return it == at_pcf_.end() ? std::nullopt : std::optional(it->second);
}

std::optional<Response>
BackgroundData::ask_pcf(const std::string& af, json& bdt, std::string& resource) {
    json asked{{"aspId", bdt.value("aspId", af)},
               {"desTimeInt", bdt.at("desiredTimeWindow")},
               {"numOfUes", bdt.at("numberOfUEs")},
               {"volPerUe", bdt.at("volumePerUE")}};
    if (bdt.contains("trafficDes")) {
        asked["trafficDes"] = bdt.at("trafficDes");
    }
    if (bdt.contains("energyInd")) {
        asked["energyInd"] = bdt.at("energyInd");
    }
    if (bdt.contains("externalGroupId")) {
        const auto group =
            send_("GET",
                  bases_.udm + "/nudm-sdm/v2/group-data/group-identifiers?ext-group-id=" +
                      encode_path_segment(bdt.at("externalGroupId").get<std::string>()),
                  nullptr);
        const auto ids = json::parse(group ? group->body : "", nullptr, false);
        if (!good(group) || !ids.is_object() || !ids.contains("intGroupId")) {
            return refusal_of("UDM", group);
        }
        asked["interGroupId"] = ids.at("intGroupId");
    }
    const auto resp = send_("POST", bases_.pcf + "/npcf-bdtpolicycontrol/v1/bdtpolicies", asked);
    const auto policy = json::parse(resp ? resp->body : "", nullptr, false);
    if (!good(resp) || !resp->headers.contains("location") || !policy.is_object()) {
        return refusal_of("PCF", resp);
    }
    const auto location = resp->headers.find("location")->second;
    resource = location.starts_with('/') ? bases_.pcf + location : location;
    for (const auto* name : {"referenceId", "transferPolicies", "selectedPolicy"}) {
        bdt.erase(name); // the network says these
    }
    const auto data = policy.value("bdtPolData", json::object());
    if (!data.contains("bdtRefId")) {
        return std::nullopt; // this PCF offers nothing
    }
    bdt["referenceId"] = data.at("bdtRefId");
    if (data.contains("selTransPolicyId")) {
        bdt["selectedPolicy"] = data.at("selTransPolicyId");
    }
    bdt["transferPolicies"] = json::array();
    for (const auto& one : data.value("transfPolicies", json::array())) {
        json offer{{"bdtPolicyId", one.at("transPolicyId")},
                   {"ratingGroup", one.at("ratingGroup")},
                   {"timeWindow", one.at("recTimeInt")}};
        if (const auto up = bits_per_second(one.value("maxBitRateUl", json()))) {
            offer["maxUplinkBandwidth"] = *up;
        }
        if (const auto down = bits_per_second(one.value("maxBitRateDl", json()))) {
            offer["maxDownlinkBandwidth"] = *down;
        }
        bdt["transferPolicies"].push_back(std::move(offer));
    }
    return std::nullopt;
}

Response BackgroundData::negotiate(const std::string& af, const std::string& id, json wanted) {
    std::string resource;
    if (auto refused = ask_pcf(af, wanted, resource)) {
        negotiations_.remove(af, id);
        return std::move(*refused);
    }
    {
        const std::lock_guard lock(mutex_);
        at_pcf_[id] = resource;
    }
    negotiations_.put(af, id, wanted);
    auto resp = Response::json(201, wanted.dump());
    resp.headers.emplace("location", std::string(kNegotiations) + af + "/subscriptions/" + id);
    return resp;
}

Response BackgroundData::replace(const std::string& af, const std::string& id, json wanted) {
    const auto before = negotiations_.get(af, id);
    const auto resource = resource_of(id);
    if (!before || !resource) {
        return not_found("No such BDT subscription");
    }
    // The choice and the switches are changed at the PCF; anything else is asked for anew.
    const auto rest = [](json bdt) {
        for (const auto* name : {"selectedPolicy",
                                 "warnNotifEnabled",
                                 "energyInd",
                                 "referenceId",
                                 "transferPolicies",
                                 "self",
                                 "notificationDestination"}) {
            bdt.erase(name);
        }
        return bdt;
    };
    if (wanted.contains("selectedPolicy") && rest(wanted) == rest(*before)) {
        json patch{{"selectedPolicy", wanted.at("selectedPolicy")}};
        for (const auto* name : {"warnNotifEnabled", "energyInd", "notificationDestination"}) {
            if (wanted.contains(name)) {
                patch[name] = wanted.at(name);
            }
        }
        return change(af, id, patch);
    }
    std::string next;
    if (auto refused = ask_pcf(af, wanted, next)) {
        return std::move(*refused); // the one before stays
    }
    if (before->value("selectedPolicy", std::int64_t{0}) != 0) {
        send_("PATCH", *resource, {{"bdtPolData", {{"selTransPolicyId", 0}}}});
    }
    send_("DELETE", *resource, nullptr);
    {
        const std::lock_guard lock(mutex_);
        at_pcf_[id] = next;
    }
    negotiations_.put(af, id, wanted);
    return Response::json(200, wanted.dump());
}

Response BackgroundData::change(const std::string& af, const std::string& id, const json& patch) {
    const auto before = negotiations_.get(af, id);
    const auto resource = resource_of(id);
    if (!before || !resource) {
        return not_found("No such BDT subscription");
    }
    json asked = json::object();
    // Its YAML asks for the choice in each patch, also in one that only turns a switch.
    if (patch.at("selectedPolicy") != before->value("selectedPolicy", json())) {
        asked["bdtPolData"] = {{"selTransPolicyId", patch.at("selectedPolicy")}};
    }
    if (patch.contains("energyInd")) {
        asked["bdtReqData"] = {{"energyInd", patch.at("energyInd")}};
    }
    if (!asked.empty()) {
        const auto resp = send_("PATCH", *resource, asked);
        if (!good(resp)) {
            return refusal_of("PCF", resp);
        }
    }
    const auto now = negotiations_.merge_patch(af, id, patch);
    return now ? Response::json(200, now->dump()) : not_found("No such BDT subscription");
}

Response BackgroundData::end(const std::string& af, const std::string& id) {
    const auto resource = resource_of(id);
    if (!negotiations_.get(af, id) || !resource) {
        return not_found("No such BDT subscription");
    }
    if (const auto resp = send_("DELETE", *resource, nullptr);
        !good(resp) && !(resp && resp->status == 404)) {
        return refusal_of("PCF", resp);
    }
    {
        const std::lock_guard lock(mutex_);
        at_pcf_.erase(id);
    }
    negotiations_.remove(af, id);
    Response resp;
    resp.status = 204;
    return resp;
}

std::string BackgroundData::url_of(const std::string& id) const {
    return bases_.udr + "/nudr-dr/v2/application-data/bdtPolicyData/" + encode_path_segment(id);
}

Response BackgroundData::apply(const std::string& af, const std::string& id, const json& wanted) {
    const auto refuse = [&](Response why) {
        applied_.remove(af, id);
        return why;
    };
    if (wanted.contains("gpsi") == wanted.contains("externalGroupId")) {
        return refuse(sbi_core::http2::problem_response(
            400,
            "Bad Request",
            "one of gpsi and externalGroupId must be present, and only one",
            "MANDATORY_IE_MISSING"));
    }
    const bool one = wanted.contains("gpsi");
    const auto who =
        send_("GET",
              one ? bases_.udm + "/nudm-sdm/v2/" +
                        encode_path_segment(wanted.at("gpsi").get<std::string>()) +
                        "/id-translation-result"
                  : bases_.udm + "/nudm-sdm/v2/group-data/group-identifiers?ext-group-id=" +
                        encode_path_segment(wanted.at("externalGroupId").get<std::string>()),
              nullptr);
    const auto ids = json::parse(who ? who->body : "", nullptr, false);
    const auto* name = one ? "supi" : "intGroupId";
    if (!good(who) || !ids.is_object() || !ids.contains(name)) {
        return refuse(refusal_of("UDM", who));
    }
    const auto resp =
        send_("PUT",
              url_of(id),
              {{one ? "supi" : "interGroupId", ids.at(name)}, {"bdtRefId", wanted.at("bdtRefId")}});
    if (!good(resp)) {
        return refuse(refusal_of("UDR", resp));
    }
    auto done = Response::json(201, wanted.dump()); // never a SUPI
    done.headers.emplace("location", std::string(kApplied) + af + "/subscriptions/" + id);
    return done;
}

Response
BackgroundData::apply_other(const std::string& af, const std::string& id, const json& patch) {
    if (!applied_.get(af, id)) {
        return not_found("No such applied BDT policy");
    }
    const auto resp = send_("PATCH", url_of(id), {{"bdtRefId", patch.at("bdtRefId")}});
    if (!good(resp)) {
        return refusal_of("UDR", resp);
    }
    const auto now = applied_.merge_patch(af, id, patch);
    return now ? Response::json(200, now->dump()) : not_found("No such applied BDT policy");
}

Response BackgroundData::end_applied(const std::string& af, const std::string& id) {
    if (!applied_.get(af, id)) {
        return not_found("No such applied BDT policy");
    }
    if (const auto resp = send_("DELETE", url_of(id), nullptr);
        !good(resp) && !(resp && resp->status == 404)) {
        return refusal_of("UDR", resp);
    }
    applied_.remove(af, id);
    Response resp;
    resp.status = 204;
    return resp;
}

} // namespace nef
