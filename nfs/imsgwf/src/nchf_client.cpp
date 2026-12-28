#include "nchf_client.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/sbi_headers.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // ChargingDataRequest (TS32291_Nchf_ConvergedCharging.yaml)
#include "diameter_core/dictionary.hpp"

namespace imsgwf {
namespace {

using nlohmann::json;
namespace dict = diameter_core::dictionary;

constexpr const char* kChargingData = "/nchf-convergedcharging/v3/chargingdata";
constexpr std::int32_t kSuccess = dict::ResultCode::kDiameterSuccess;
constexpr std::int32_t kServiceDenied = dict::ResultCode::kDiameterEndUserServiceDenied;
constexpr std::int32_t kNotApplicable = 4011; // DIAMETER_CREDIT_CONTROL_NOT_APPLICABLE, RFC 4006
constexpr std::int32_t kLimitReached = dict::ResultCode::kDiameterCreditLimitReached;
constexpr std::int32_t kUnableToComply = dict::ResultCode::kDiameterUnableToComply;

// The digits of "tel:+15550199" as a GPSI; other public identities have no GPSI of their own.
std::optional<std::string> gpsi_of(const std::string& served_user) {
    constexpr std::string_view kTel = "tel:+";
    if (!served_user.starts_with(kTel)) {
        return std::nullopt;
    }
    const auto digits = served_user.substr(kTel.size());
    const bool number =
        digits.size() >= 5 && digits.size() <= 15 &&
        std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
    return number ? std::optional("msisdn-" + digits) : std::nullopt;
}

// TS 32.291 ResultCode of a rating group, and the application errors of its table 6.1.7.3-1.
std::int32_t result_of(const std::string& code) {
    if (code == "SUCCESS") {
        return kSuccess;
    }
    if (code == "QUOTA_MANAGEMENT_NOT_APPLICABLE" || code == "CHARGING_NOT_APPLICABLE") {
        return kNotApplicable;
    }
    if (code == "QUOTA_LIMIT_REACHED") {
        return kLimitReached;
    }
    if (code == "END_USER_SERVICE_DENIED" || code == "END_USER_REQUEST_DENIED") {
        return kServiceDenied;
    }
    return kUnableToComply;
}

} // namespace

json charging_data_request(const ChargingRequest& request,
                           const std::string& nf_instance_id,
                           const std::string& timestamp) {
    // TS 32.260 table 6.4.2.2.1.
    json ims{{"iMSNodeFunctionality", "IMS_GWF"},
             {"roleOfNode", request.originating ? "ORIGINATING" : "TERMINATING"},
             {"eventType", {{"sIPMethod", "INVITE"}}}};
    if (request.type == dict::Dcc::CcRequestType::kTermination) {
        ims["eventType"]["sIPMethod"] = "BYE";
    }
    if (const auto gpsi = gpsi_of(request.served_user)) {
        ims["userInformation"]["servedGPSI"] = *gpsi;
    }
    if (!request.call_id.empty()) {
        ims["userSessionID"] = request.call_id;
    }
    if (!request.calling_party.empty()) {
        ims["callingPartyAddresses"] = json::array({request.calling_party});
    }
    if (!request.called_party.empty()) {
        ims["calledPartyAddress"] = request.called_party;
    }
    if (!request.icid.empty()) {
        ims["imsChargingIdentifier"] = request.icid;
    }
    if (!request.access_network.empty()) {
        ims["accessNetworkInformation"] = json::array({request.access_network});
    }

    json usage{{"ratingGroup", request.rating_group}};
    if (request.requested_s) {
        usage["requestedUnit"] = json{{"time", *request.requested_s}};
    }
    if (request.used_s) {
        json used{{"localSequenceNumber", request.number},
                  {"quotaManagementIndicator", "ONLINE_CHARGING"},
                  {"time", *request.used_s}};
        usage["usedUnitContainer"] = json::array({std::move(used)});
    }
    json body{{"subscriberIdentifier", "imsi-" + request.imsi},
              {"nfConsumerIdentification",
               {{"nodeFunctionality", "IMS_Node"}, {"nFName", nf_instance_id}}},
              {"invocationTimeStamp", timestamp},
              {"invocationSequenceNumber", request.number},
              {"iMSChargingInformation", std::move(ims)}};
    body["multipleUnitUsage"] = json::array({std::move(usage)});
    // Read back through the generated DTO, so a wrong shape fails here.
    return body.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>();
}

std::optional<ChargingAnswer> read_charging_data_response(const std::string& body,
                                                          std::uint32_t rating_group) {
    try {
        const auto response =
            json::parse(body).get<sbi_gen::ChargingDataResponse_Nchf_ConvergedCharging>();
        ChargingAnswer out{.result = kSuccess};
        if (response.multipleUnitInformation) {
            for (const auto& info : *response.multipleUnitInformation) {
                if (static_cast<std::uint32_t>(info.ratingGroup) != rating_group) {
                    continue;
                }
                if (info.resultCode) {
                    out.unit_result = result_of(info.resultCode->value);
                }
                if (info.grantedUnit && info.grantedUnit->time) {
                    out.granted_s = static_cast<std::uint32_t>(*info.grantedUnit->time);
                    out.validity_s = static_cast<std::uint32_t>(info.validityTime.value_or(0));
                }
                out.final_units = info.finalUnitIndication.has_value();
            }
        }
        return out;
    } catch (const json::exception& error) {
        spdlog::warn("imsgwf: malformed ChargingDataResponse from the CHF: {}", error.what());
        return std::nullopt;
    }
}

NchfClient::NchfClient(sbi_core::http2::TlsConfig tls, Config config)
    : config_(std::move(config)), client_(std::move(tls)) {
    client_.set_timeouts(config_.answer_within, config_.answer_within);
}

std::optional<ChargingAnswer> NchfClient::charge(const ChargingRequest& request) {
    const bool initial = request.type == dict::Dcc::CcRequestType::kInitial;
    const bool end = request.type == dict::Dcc::CcRequestType::kTermination;
    if (!initial && request.resource.empty()) {
        return std::nullopt;
    }
    auto body = charging_data_request(request,
                                      config_.nf_instance_id,
                                      sbi_core::format_rfc3339(std::chrono::system_clock::now()));
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = initial ? config_.chf_base_url + kChargingData
                      : request.resource + (end ? "/release" : "/update");
    req.headers.emplace("content-type", "application/json");
    // TS 29.500 5.2.8: the CHF recognises a repeated request and does not charge it twice.
    req.headers.emplace(
        std::string(sbi_core::headers::kRequestInfo),
        "idempotency-key=" + request.session_id.substr(request.session_id.rfind(';') + 1) + "-" +
            std::to_string(request.number));
    req.body = body.dump();
    auto response = client_.send(req);
    if (!response) {
        body["retransmissionIndicator"] = true;
        req.body = body.dump();
        response = client_.send(req);
    }
    if (!response) {
        spdlog::warn("imsgwf: no answer from the CHF: {}", response.error());
        return std::nullopt;
    }
    if (response->status == 204 && end) {
        return ChargingAnswer{.result = kSuccess};
    }
    if (response->status != 200 && response->status != 201) {
        if (response->status >= 500) {
            spdlog::warn("imsgwf: the CHF answered {}", response->status);
            return std::nullopt; // failure handling, as without an answer
        }
        const auto problem = json::parse(response->body, nullptr, false);
        return ChargingAnswer{.result =
                                  result_of(problem.is_object() ? problem.value("cause", "") : "")};
    }
    auto answer = read_charging_data_response(response->body, request.rating_group);
    if (!initial) {
        return answer;
    }
    const auto location = response->headers.find("location");
    const auto slash =
        location == response->headers.end() ? std::string::npos : location->second.rfind('/');
    if (slash == std::string::npos || slash + 1 == location->second.size()) {
        spdlog::warn("imsgwf: the CHF named no resource for a call");
        return std::nullopt;
    }
    const auto resource = config_.chf_base_url + kChargingData + location->second.substr(slash);
    if (answer) {
        answer->resource = resource;
    }
    if (!answer || answer->granted_s.value_or(0) == 0) {
        // The call will not be charged; over Nchf there is a session to end all the same.
        auto release = request;
        release.type = dict::Dcc::CcRequestType::kTermination;
        release.number = request.number + 1;
        release.requested_s.reset();
        release.used_s = 0;
        release.resource = resource;
        (void)charge(release);
    }
    return answer;
}

} // namespace imsgwf
