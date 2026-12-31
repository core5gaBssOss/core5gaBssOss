#include "ue_identity.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

namespace nef {

using nlohmann::json;
using sbi_core::uri::encode_query_value;

std::string binding_query(const json& ue_id_req) {
    std::string out;
    if (const auto mac = ue_id_req.find("ueMacAddr"); mac != ue_id_req.end()) {
        out = "macAddr48=" + encode_query_value(mac->get<std::string>());
    } else if (const auto ip = ue_id_req.find("ueIpAddr"); ip != ue_id_req.end()) {
        if (ip->contains("ipv4Addr")) {
            out = "ipv4Addr=" + encode_query_value(ip->at("ipv4Addr").get<std::string>());
        } else if (ip->contains("ipv6Addr")) {
            out =
                "ipv6Prefix=" + encode_query_value(ip->at("ipv6Addr").get<std::string>() + "/128");
        } else if (ip->contains("ipv6Prefix")) {
            out = "ipv6Prefix=" + encode_query_value(ip->at("ipv6Prefix").get<std::string>());
        }
    }
    if (out.empty()) {
        return out;
    }
    for (const char* name : {"ipDomain", "dnn"}) {
        if (ue_id_req.contains(name)) {
            out += std::string("&") + name + "=" +
                   encode_query_value(ue_id_req.at(name).get<std::string>());
        }
    }
    if (ue_id_req.contains("snssai")) {
        out += "&snssai=" + encode_query_value(ue_id_req.at("snssai").dump());
    }
    return out;
}

std::string identifier_query(const json& ue_id_req) {
    auto out = "af-id=" + encode_query_value(ue_id_req.at("afId").get<std::string>()) +
               "&requested-gpsi-type=EXT_ID";
    if (ue_id_req.contains("mtcProviderId")) {
        out += "&mtc-provider-info=" +
               encode_query_value(ue_id_req.at("mtcProviderId").get<std::string>());
    }
    return out;
}

sbi_core::http2::Response af_specific_ue_id(influence::Broker& core,
                                            const std::string& bsf_base_url,
                                            const std::string& udm_base_url,
                                            const json& ue_id_req) {
    const auto query = binding_query(ue_id_req);
    if (query.empty()) {
        return sbi_core::http2::problem_response(
            400, "Bad Request", "ueIpAddr has no address", "MANDATORY_IE_INCORRECT");
    }
    const auto text = [](const json& from, const char* name) {
        const auto it = from.is_object() ? from.find(name) : from.end();
        return it != from.end() && it->is_string() ? it->get<std::string>() : std::string{};
    };
    const auto session =
        core.ask("GET", bsf_base_url + "/nbsf-management/v1/pcfBindings?" + query, nullptr);
    if (!session.has_value()) {
        return session.error();
    }
    const auto supi = text(session->at("body"), "supi"); // 204: nobody has the address
    if (supi.empty()) {
        return sbi_core::http2::problem_response(
            404, "Not Found", "no phone has this address", "UE_NOT_FOUND");
    }
    const auto who =
        core.ask("GET",
                 udm_base_url + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) +
                     "/id-translation-result?" + identifier_query(ue_id_req),
                 nullptr);
    if (!who.has_value() && who.error().status != 404) {
        return who.error();
    }
    // Only an External Identifier: another GPSI would tell the AF the number of the phone.
    constexpr const char* kStart = "extid-";
    const auto gpsi = who.has_value() ? text(who->at("body"), "gpsi") : std::string{};
    if (!gpsi.starts_with(kStart)) {
        return sbi_core::http2::problem_response(404,
                                                 "Not Found",
                                                 "there is no identifier of this phone for this AF",
                                                 "UE_ID_NOT_AVAILABLE");
    }
    return sbi_core::http2::Response::json(
        200, json{{"externalId", gpsi.substr(std::string(kStart).size())}}.dump());
}

} // namespace nef
