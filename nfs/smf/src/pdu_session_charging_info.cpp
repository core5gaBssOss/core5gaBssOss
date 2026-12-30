#include "pdu_session_charging_info.hpp"

#include <string>
#include <string_view>

namespace smf {

std::optional<sbi_gen::PDUSessionChargingInformation_Nchf_ConvergedCharging>
pdu_session_charging_information_from(const nlohmann::json& sm_context) {
    const auto pdu_session_id = sm_context.find("pduSessionId");
    const auto dnn = sm_context.find("dnn");
    if (pdu_session_id == sm_context.end() || !pdu_session_id->is_number_integer() ||
        dnn == sm_context.end() || !dnn->is_string() || dnn->get<std::string>().empty()) {
        return std::nullopt;
    }

    sbi_gen::PDUSessionInformation_Nchf_ConvergedCharging pdu{};
    pdu.pduSessionID = pdu_session_id->get<sbi_gen::PduSessionId>();
    pdu.dnnId = dnn->get<std::string>();
    if (const auto snssai = sm_context.find("sNssai");
        snssai != sm_context.end() && snssai->is_object()) {
        sbi_gen::NetworkSlicingInfo_Nchf_ConvergedCharging slicing{};
        slicing.sNSSAI = snssai->get<sbi_gen::Snssai>();
        pdu.networkSlicingInfo = slicing;
    }
    if (const auto v = sm_context.find("servingNetwork"); v != sm_context.end()) {
        pdu.servingCNPlmnId = v->get<sbi_gen::PlmnId_CommonData>();
    }
    if (const auto v = sm_context.find("hPlmnId"); v != sm_context.end()) {
        pdu.hPlmnId = v->get<sbi_gen::PlmnId_CommonData>();
    }
    if (const auto v = sm_context.find("ratType"); v != sm_context.end()) {
        pdu.ratType = v->get<sbi_gen::RatType>();
    }

    sbi_gen::PDUSessionChargingInformation_Nchf_ConvergedCharging info{};
    info.pduSessionInformation = pdu;
    if (const auto v = sm_context.find("gpsi"); v != sm_context.end() && v->is_string()) {
        info.userInformation.emplace().servedGPSI = v->get<std::string>();
    }
    return info;
}

std::optional<nlohmann::json> home_plmn_of(const std::string& supi,
                                           const nlohmann::json& home_plmns) {
    constexpr std::string_view kImsi = "imsi-";
    if (!supi.starts_with(kImsi)) {
        return std::nullopt;
    }
    std::optional<nlohmann::json> best;
    std::size_t best_length = 0;
    for (const auto& plmn : home_plmns) {
        const auto digits = plmn.at("mcc").get<std::string>() + plmn.at("mnc").get<std::string>();
        if (digits.size() > best_length &&
            std::string_view(supi).substr(kImsi.size()).starts_with(digits)) {
            best = plmn;
            best_length = digits.size();
        }
    }
    return best;
}

} // namespace smf
