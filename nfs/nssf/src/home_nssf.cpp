#include "home_nssf.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

namespace nssf {

using nlohmann::json;
using sbi_core::http2::problem_response;

sbi_core::http2::Response ask_home_nssf(const sbi_core::roaming::Settings& networks,
                                        sbi_core::roaming::PartnerClient& home_nssfs,
                                        const json& home_plmn,
                                        const json& session,
                                        const std::string& nf_instance_id) {
    const auto id = sbi_core::roaming::network_id(home_plmn);
    if (!session.contains("homeSnssai")) {
        return problem_response(
            400,
            "Invalid query parameter",
            "a home routed session needs homeSnssai",
            "OPTIONAL_QUERY_PARAM_INCORRECT",
            {sbi_core::invalid_query_param("slice-info-request-for-pdu-session", "no homeSnssai")});
    }
    const auto* partner = networks.partner(home_plmn);
    if (partner == nullptr) {
        return problem_response(403,
                                "S-NSSAI not supported",
                                "no agreement with network " + id,
                                "SNSSAI_NOT_SUPPORTED");
    }
    // Table 6.1.6.2.11-1: towards the home NSSF, sNssai is the S-NSSAI of the home network.
    const json asked{{"sNssai", session.at("homeSnssai")},
                     {"roamingIndication", "HOME_ROUTED_ROAMING"}};
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url =
        "/nnssf-nsselection/v2/network-slice-information?nf-type=NSSF&nf-id=" + nf_instance_id +
        "&slice-info-request-for-pdu-session=" + sbi_core::uri::encode_query_value(asked.dump());
    const auto answer = home_nssfs.send(*partner, std::move(req));
    if (!answer.has_value()) {
        spdlog::warn("nssf: the NSSF of network {} gives no answer: {}", id, answer.error());
        return problem_response(504,
                                "Gateway Timeout",
                                "the NSSF of network " + id + " gives no answer",
                                "TARGET_NF_NOT_REACHABLE");
    }
    sbi_core::http2::Response out;
    out.status = static_cast<int>(answer->status);
    out.body = answer->body;
    if (const auto type = answer->headers.find("content-type"); type != answer->headers.end()) {
        out.headers.emplace("content-type", type->second);
    }
    return out;
}

} // namespace nssf
