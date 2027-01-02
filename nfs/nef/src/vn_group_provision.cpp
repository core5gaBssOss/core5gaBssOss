#include "vn_group_provision.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace nef {

using nlohmann::json;
using sbi_core::http2::ClientResponse;
using sbi_core::http2::problem_response;
using sbi_core::http2::Response;

namespace {

constexpr const char* kParams = "5gLanParams";

Response not_found() {
    return problem_response(
        404, "Not Found", "No such 5GLAN parameter provisioning", "SUBSCRIPTION_NOT_FOUND");
}

// What the AF is told of an error of the UDM. Its cause, when it has one (TS 29.522 5.7.4).
Response refusal_of(const std::optional<ClientResponse>& resp) {
    if (resp && (resp->status == 400 || resp->status == 403 || resp->status == 404)) {
        const auto problem = json::parse(resp->body, nullptr, false);
        const auto text = [&](const char* name) {
            return problem.is_object() && problem.contains(name) && problem.at(name).is_string()
                       ? std::optional(problem.at(name).get<std::string>())
                       : std::nullopt;
        };
        return problem_response(static_cast<int>(resp->status),
                                resp->status == 400   ? "Bad Request"
                                : resp->status == 403 ? "Forbidden"
                                                      : "Not Found",
                                text("detail").value_or("the UDM refused the group"),
                                text("cause"));
    }
    spdlog::warn("nef: the UDM did not take a 5G VN group (status={})", resp ? resp->status : 0);
    return problem_response(
        500, "Internal Server Error", "5G VN groups are not available", "SYSTEM_FAILURE");
}

bool good(const std::optional<ClientResponse>& resp) {
    return resp && resp->status >= 200 && resp->status < 300;
}

// The PDU session types of a group, each once.
json session_types(const json& params) {
    json out = json::array({params.at("sessionType")});
    for (const auto& type : params.value("sessionTypes", json::array())) {
        if (std::ranges::find(out, type) == out.end()) {
            out.push_back(type);
        }
    }
    return out;
}

} // namespace

json vn_group_configuration(const std::string& af, const json& params) {
    json data{{"dnn", params.at("dnn")},
              {"sNssai", params.at("snssai")},
              {"pduSessionTypes", session_types(params)}};
    json applications = json::array(); // AppDescriptor of Nudm_SDM has one application
    for (const auto& system : params.at("appDesps")) {
        for (const auto& application : system.at("appIds")) {
            applications.push_back({{"osId", system.at("osId")}, {"appId", application}});
        }
    }
    if (!applications.empty()) {
        data["appDescriptors"] = std::move(applications);
    }
    json address;
    for (const auto& [theirs, ours] :
         {std::pair{"aaaIpv4Addr", "ipv4Addr"}, std::pair{"aaaIpv6Addr", "ipv6Addr"}}) {
        if (params.contains(theirs)) {
            address[ours] = params.at(theirs);
        }
    }
    if (address.contains("ipv4Addr") && address.contains("ipv6Addr")) { // IpAddress has one
        data["additionalDnAaaAddresses"] = json::array({{{"ipv6Addr", address.at("ipv6Addr")}}});
        address.erase("ipv6Addr");
    }
    if (!address.is_null()) {
        data["dnAaaAddress"] = std::move(address);
    }
    for (const auto& usage : params.value("aaaUsgs", json::array())) {
        if (usage == "AUTH") {
            data["secondaryAuth"] = true;
        } else if (usage == "IP_ALLOC") {
            data["dnAaaIpAddressAllocation"] = true;
        }
    }
    for (const auto& [theirs, ours] : {std::pair{"vnGroupCommInd", "5gVnGroupCommunicationInd"},
                                       std::pair{"vnGroupCommType", "5gVnGroupCommunicationType"},
                                       std::pair{"upSecurity", "upSecurity"}}) {
        if (params.contains(theirs)) {
            data[ours] = params.at(theirs);
        }
    }
    if (params.contains("maxGrpDataRateInfo")) {
        const auto& rate = params.at("maxGrpDataRateInfo");
        for (const auto& [theirs, ours] :
             {std::pair{"maxGrpDataRateUl", "uplink"}, std::pair{"maxGrpDataRateDl", "downlink"}}) {
            if (rate.contains(theirs)) {
                data["maxGroupDataRate"][ours] = rate.at(theirs);
            }
        }
    }
    json members = json::array();
    for (const auto& gpsi : params.at("gpsis")) {
        if (std::ranges::find(members, gpsi) == members.end()) {
            members.push_back(gpsi);
        }
    }
    json out{
        {"5gVnGroupData", std::move(data)}, {"members", std::move(members)}, {"afInstanceId", af}};
    if (params.contains("mtcProviderId")) {
        out["mtcProviderInformation"] = params.at("mtcProviderId");
    }
    return out;
}

std::string VnGroupProvision::url_of(const json& document) const {
    return udm_base_ + "/nudm-pp/v1/5g-vn-groups/" +
           sbi_core::uri::encode_path_segment(
               document.at(kParams).at("exterGroupId").get<std::string>());
}

std::optional<Response>
VnGroupProvision::create(const std::string& af, const std::string& id, const json& document) {
    const std::lock_guard lock(changing_);
    auto refused = make(af, document);
    if (refused) {
        documents_.remove(af, id);
    }
    return refused;
}

std::optional<Response> VnGroupProvision::make(const std::string& af, const json& document) {
    const auto& params = document.at(kParams);
    const auto url = url_of(document);
    const auto there = send_("GET", url, json());
    if (good(there)) {
        // The AF's own may be made again: after a restart this NEF does not know its documents.
        const auto group = json::parse(there->body, nullptr, false);
        const auto documents = documents_.list(af); // `document` is there already
        const auto same = std::ranges::count_if(documents, [&](const json& other) {
            return other.at(kParams).at("exterGroupId") == params.at("exterGroupId");
        });
        if (!group.is_object() || group.value("afInstanceId", "") != af || same > 1) {
            return problem_response(
                403, "Forbidden", "the 5G VN group exists already", std::nullopt);
        }
    } else if (!there || there->status != 404) {
        return refusal_of(there);
    }
    const auto made = send_("PUT", url, vn_group_configuration(af, params));
    return good(made) ? std::nullopt : std::optional(refusal_of(made));
}

Response
VnGroupProvision::replace(const std::string& af, const std::string& id, const json& wanted) {
    const std::lock_guard lock(changing_);
    const auto before = documents_.get(af, id);
    if (!before) {
        return not_found();
    }
    const auto& was = before->at(kParams);
    const auto& params = wanted.at(kParams);
    // 4.4.15.3: "shall not be updated/modified".
    for (const char* fixed : {"exterGroupId", "dnn", "snssai", "upSecurity"}) {
        if (was.value(fixed, json()) != params.value(fixed, json())) {
            return problem_response(400,
                                    "Bad Request",
                                    std::string(fixed) + " of a 5G VN group cannot be changed",
                                    "MANDATORY_IE_INCORRECT");
        }
    }
    if (session_types(was) != session_types(params)) {
        return problem_response(400,
                                "Bad Request",
                                "the session types of a 5G VN group cannot be changed",
                                "MANDATORY_IE_INCORRECT");
    }
    // A merge patch: what the group does not have any more is taken away by name.
    auto patch = vn_group_configuration(af, params);
    const auto gone = [](const json& old, json& now) {
        for (const auto& [name, value] : old.items()) {
            if (!now.contains(name)) {
                now[name] = nullptr;
            }
        }
    };
    const auto old = vn_group_configuration(af, was);
    gone(old, patch);
    gone(old.at("5gVnGroupData"), patch.at("5gVnGroupData"));
    if (const auto changed = send_("PATCH", url_of(wanted), patch); !good(changed)) {
        return refusal_of(changed);
    }
    return documents_.put(af, id, wanted) ? Response::json(200, wanted.dump()) : not_found();
}

Response VnGroupProvision::end(const std::string& af, const std::string& id) {
    const std::lock_guard lock(changing_);
    const auto document = documents_.get(af, id);
    if (!document) {
        return not_found();
    }
    if (const auto ended = send_("DELETE", url_of(*document), json());
        !good(ended) && !(ended && ended->status == 404)) { // not there: it is ended
        return refusal_of(ended);
    }
    documents_.remove(af, id);
    Response resp;
    resp.status = 204;
    return resp;
}

} // namespace nef
