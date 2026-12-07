#include "pdu_session_charging_info.hpp"

#include <string>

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

    sbi_gen::PDUSessionChargingInformation_Nchf_ConvergedCharging info{};
    info.pduSessionInformation = pdu;
    return info;
}

} // namespace smf
