#include "am_policy.hpp"

#include <AMF-UE-NGAP-ID.h>
#include <IndexToRFSP.h>
#include <InitiatingMessage.h>
#include <NGAP-PDU.h>
#include <RAN-UE-NGAP-ID.h>
#include <TimeSyncAssistanceInfo.h>
#include <UEContextModificationRequest.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "ngap_core/ngap_codec.hpp"

namespace amf {
namespace {

using nlohmann::json;

std::string lower(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

} // namespace

bool take_policy_update(json& ue_context, const json& policy_update) {
    const auto before = rfsp_of(ue_context);
    for (const char* key : {"triggers",
                            "servAreaRes",
                            "rfsp",
                            "ueAmbr",
                            "pcfUeInfo",
                            "matchPdus",
                            "asTimeDisParam"}) {
        const auto found = policy_update.find(key);
        if (found == policy_update.end()) {
            continue;
        }
        if (found->is_null()) {
            ue_context.erase(key);
        } else {
            ue_context[key] = *found;
        }
    }
    return rfsp_of(ue_context) != before;
}

std::optional<long> rfsp_of(const json& ue_context) {
    const auto found = ue_context.find("rfsp");
    return found != ue_context.end() && found->is_number_integer()
               ? std::optional(found->get<long>())
               : std::nullopt;
}

std::optional<AccessTime> access_time_of(const json& ue_context) {
    const auto found = ue_context.find("asTimeDisParam");
    if (found == ue_context.end() || !found->is_object()) {
        return std::nullopt;
    }
    if (!found->value("asTimeDistInd", false)) {
        return AccessTime{};
    }
    // TS 38.413 9.3.1.220: the budget is there when enabled, 1 to 1000000 ns.
    const auto budget = found->find("uuErrorBudget");
    if (budget == found->end() || !budget->is_number_integer() || budget->get<long>() < 1) {
        return std::nullopt;
    }
    return AccessTime{.enabled = true, .error_budget_ns = budget->get<long>()};
}

json pcf_to_tell_of(const json& ue_context, const std::string& dnn, const json& snssai) {
    if (!ue_context.contains("pcfUeInfo") || !ue_context.contains("matchPdus")) {
        return nullptr;
    }
    const auto asked = lower(dnn);
    const auto matches = [&](const json& session) {
        // TS 29.507 table 5.6.2.2-1 NOTE 2: a DNN there without an Operator Identifier stands for
        // any (TS 23.003 9.1: that identifier begins with "mnc").
        const auto wanted = lower(session.value("dnn", ""));
        const auto& slice = session.at("snssai");
        return (asked == wanted || asked.starts_with(wanted + ".mnc")) &&
               slice.at("sst") == snssai.at("sst") &&
               lower(slice.value("sd", "")) == lower(snssai.value("sd", ""));
    };
    return std::ranges::any_of(ue_context.at("matchPdus"), matches) ? ue_context.at("pcfUeInfo")
                                                                    : json(nullptr);
}

namespace ngap {

void add_access_time(ConcreteProtocolIE_Container*& ies, const AccessTime& time) {
    TimeSyncAssistanceInfo_t info{};
    info.timeDistributionIndication =
        time.enabled ? TimeSyncAssistanceInfo__timeDistributionIndication_enabled
                     : TimeSyncAssistanceInfo__timeDistributionIndication_disabled;
    long budget = time.error_budget_ns;
    if (time.enabled) {
        info.uUTimeSyncErrorBudget = &budget; // copied by make_ie
    }
    ::ngap::add_ie(
        ies, ::ngap::make_ie(326, Criticality_ignore, &asn_DEF_TimeSyncAssistanceInfo, &info));
}

std::vector<std::uint8_t> encode_policy_change(std::uint32_t amf_ue_id,
                                               std::uint32_t ran_ue_id,
                                               std::optional<long> rfsp,
                                               const std::optional<AccessTime>& time) {
    // specs/NGAP/ngap-17.9.asn: id-UEContextModification 40; ids 10, 85, 31 and 326.
    UEContextModificationRequest_t req{};
    AMF_UE_NGAP_ID_t amf_id{};
    asn_ulong2INTEGER(&amf_id, amf_ue_id);
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(10, Criticality_reject, &asn_DEF_AMF_UE_NGAP_ID, &amf_id));
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_AMF_UE_NGAP_ID, &amf_id);
    RAN_UE_NGAP_ID_t ran_id = ran_ue_id;
    ::ngap::add_ie(req.protocolIEs,
                   ::ngap::make_ie(85, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran_id));
    if (rfsp.has_value()) {
        IndexToRFSP_t index = *rfsp;
        ::ngap::add_ie(req.protocolIEs,
                       ::ngap::make_ie(31, Criticality_ignore, &asn_DEF_IndexToRFSP, &index));
    }
    if (time.has_value()) {
        add_access_time(req.protocolIEs, *time);
    }

    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage =
        static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    pdu.choice.initiatingMessage->procedureCode = 40;
    pdu.choice.initiatingMessage->criticality = Criticality_reject;
    pdu.choice.initiatingMessage->value.present =
        InitiatingMessage__value_PR_UEContextModificationRequest;
    pdu.choice.initiatingMessage->value.choice.UEContextModificationRequest = req;
    auto bytes = ::ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return bytes;
}

} // namespace ngap
} // namespace amf
