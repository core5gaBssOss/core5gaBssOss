#include "udm_client.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // SmsfRegistration (TS29503_Nudm_UECM.yaml)

namespace smsf {

using nlohmann::json;

namespace {

std::string cause_of(const std::string& body) {
    const auto problem = json::parse(body, nullptr, false);
    if (!problem.is_object() || !problem.contains("cause") || !problem.at("cause").is_string()) {
        return {};
    }
    return problem.at("cause").get<std::string>();
}

// The UDM's refusal as this service's own (TS 29.540 table 6.1.7.3-1): 404 = the user is not
// found, 403 = the service is not allowed. Everything else, no answer included, is a failure of
// this request (TS 29.500 table 5.2.7.2-1 SYSTEM_FAILURE).
UdmRefusal refusal(const char* operation,
                   const tl::expected<sbi_core::http2::ClientResponse, std::string>& resp) {
    if (!resp) {
        return {500, "SYSTEM_FAILURE", std::string(operation) + ": no answer: " + resp.error()};
    }
    const auto detail = std::string(operation) + ": the UDM answered " +
                        std::to_string(resp->status) + " " + cause_of(resp->body);
    if (resp->status == 404) {
        return {404, "USER_NOT_FOUND", detail};
    }
    if (resp->status == 403) {
        return {403, "SERVICE_NOT_ALLOWED", detail};
    }
    return {500, "SYSTEM_FAILURE", detail};
}

} // namespace

UdmClient::UdmClient(UdmClientConfig config, sbi_core::http2::TlsConfig tls)
    : config_(std::move(config)), client_(std::move(tls)) {}

std::string UdmClient::registration_url(const std::string& supi,
                                        const std::string& access_type) const {
    return config_.base_url + "/nudm-uecm/v1/" + sbi_core::uri::encode_path_segment(supi) +
           "/registrations/" +
           (access_type == "NON_3GPP_ACCESS" ? "smsf-non-3gpp-access" : "smsf-3gpp-access");
}

tl::expected<void, UdmRefusal> UdmClient::register_smsf(const std::string& supi,
                                                        const std::string& access_type) {
    // Built as JSON and read back through the generated DTO, so a wrong shape fails here.
    const json body = json{
        {"smsfInstanceId", config_.smsf_instance_id},
        {"plmnId", config_.plmn_id},
        {"registrationTime", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
        // TS 29.503 5.3.2.2.5: included when the SMSF takes MT SMS over SBI (send-mt-sms).
        {"smsfSbiSupInd",
         true}}.get<sbi_gen::SmsfRegistration>();
    sbi_core::http2::ClientRequest req;
    req.method = "PUT";
    req.url = registration_url(supi, access_type);
    req.headers.emplace("content-type", "application/json");
    req.body = body.dump();
    const auto resp = client_.send(req);
    if (!resp || (resp->status != 200 && resp->status != 201 && resp->status != 204)) {
        return tl::unexpected(refusal("Nudm_UECM_Registration", resp));
    }
    spdlog::info("smsf: registered at the UDM for {} on {}", supi, access_type);
    return {};
}

bool UdmClient::deregister_smsf(const std::string& supi, const std::string& access_type) {
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = registration_url(supi, access_type);
    const auto resp = client_.send(req);
    if (!resp || (resp->status != 204 && resp->status != 404)) {
        spdlog::warn("smsf: {} still registered at the UDM on {}: {}",
                     supi,
                     access_type,
                     refusal("Nudm_UECM_Deregistration", resp).detail);
        return false;
    }
    spdlog::info("smsf: deregistered at the UDM for {} on {}", supi, access_type);
    return true;
}

tl::expected<std::optional<json>, UdmRefusal>
UdmClient::sms_management_data(const std::string& supi) {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = config_.base_url + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) +
              "/sms-mng-data?plmn-id=" + sbi_core::uri::encode_path_segment(config_.plmn_id.dump());
    const auto resp = client_.send(req);
    if (resp && resp->status == 404 && cause_of(resp->body) == "DATA_NOT_FOUND") {
        return std::optional<json>{};
    }
    if (!resp || resp->status != 200) {
        return tl::unexpected(refusal("Nudm_SDM_Get sms-mng-data", resp));
    }
    auto data = json::parse(resp->body, nullptr, false);
    if (!data.is_object()) {
        return tl::unexpected(UdmRefusal{
            500, "SYSTEM_FAILURE", "Nudm_SDM_Get sms-mng-data: the answer is not a JSON object"});
    }
    return std::make_optional(std::move(data));
}

} // namespace smsf
