#include "sms_procedures.hpp"

namespace smsf {

using sms_core::Bytes;
using sms_core::CpMessageType;
using sms_core::RpMessage;
using sms_core::RpMti;

tl::expected<UplinkOutcome, std::string>
process_uplink_sms(std::span<const std::uint8_t> payload,
                   const MoSmsPolicy& policy,
                   std::chrono::system_clock::time_point now) {
    auto cp = sms_core::decode_cp(payload);
    if (!cp) {
        return tl::unexpected(cp.error());
    }
    UplinkOutcome out;
    out.cp = *cp;
    if (cp->type != CpMessageType::Data) {
        return out; // CP-ACK / CP-ERROR: nothing to answer
    }
    out.downlink.push_back(sms_core::encode_cp(sms_core::make_cp_ack(*cp)));

    auto rp = sms_core::decode_rp(cp->rpdu);
    if (!rp) {
        // The CP-DATA itself was received, so it is acknowledged; an undecodable RPDU carries no
        // usable RP-Message Reference to answer with, so no RP reply is fabricated.
        out.rp_error = "RPDU: " + rp.error();
        return out;
    }
    out.rp = *rp;

    RpMessage reply;
    reply.mti = RpMti::ErrorNetworkToMs;
    reply.message_reference = rp->message_reference;
    switch (rp->mti) {
        case RpMti::DataMsToNetwork: {
            auto tpdu = sms_core::decode_mo_tpdu(*rp->user_data);
            if (!tpdu || (tpdu->type != sms_core::TpduType::Submit &&
                          tpdu->type != sms_core::TpduType::Command)) {
                reply.cause = 96; // Invalid mandatory information (table 8.4 part 1)
                break;
            }
            out.tpdu = *tpdu;
            if (policy.refuse_mo_rp_cause) {
                reply.cause = *policy.refuse_mo_rp_cause;
                break;
            }
            reply.cause = policy.no_iwmsc_rp_cause;
            reply.user_data = sms_core::encode_submit_report_error(policy.no_iwmsc_tp_failure_cause,
                                                                   sms_core::encode_scts(now));
            if (policy.forward_to_iwmsc) {
                out.forward = true; // the fallback reply waits for the SMS-IWMSC's answer
                out.rp_reply = std::move(reply);
                return out;
            }
            break;
        }
        case RpMti::SmmaMsToNetwork:
            reply.cause = policy.no_iwmsc_rp_cause;
            break;
        case RpMti::AckMsToNetwork:
        case RpMti::ErrorMsToNetwork:
            return out; // MT acknowledgements: CP-ACK only
        default:
            reply.cause = 97; // Message type non-existent or not implemented (network -> MS MTI)
            break;
    }
    out.downlink.push_back(
        sms_core::encode_cp(sms_core::make_cp_data_reply(*cp, sms_core::encode_rp(reply))));
    out.rp_reply = std::move(reply);
    return out;
}

std::uint8_t rp_cause_for_iwmsc_error(long http_status, std::string_view cause) {
    // TS 24.011 table 8.4 part 1 values, as TS 23.540 table 5.3.2-2 assigns them.
    if (http_status == 400 && (cause == "SMS_PAYLOAD_MISSING" || cause == "SMS_PAYLOAD_ERROR")) {
        return 99; // Information element non-existent or not implemented
    }
    if (http_status == 403) {
        if (cause == "FACILITY_NOT_SUPPORTED") {
            return 69; // Requested facility not implemented
        }
        if (cause == "UNKNOWN_SERVICE_CENTRE_ADDRESS") {
            return 1; // Unassigned (unallocated) number
        }
        if (cause == "SERVICE_CENTRE_CONGESTION") {
            return 42; // Congestion
        }
        if (cause == "USER_NOT_SERVICE_CENTER") {
            return 28; // Unidentified subscriber
        }
        if (cause == "INVALID_SME_ADDRESS") {
            return 21; // Short message transfer rejected
        }
    }
    return 38; // timeout, unspecified 4xx/5xx: Network out of order
}

tl::expected<RpMessage, std::string> rp_reply_from_iwmsc(std::span<const std::uint8_t> payload,
                                                         std::uint8_t message_reference) {
    auto cp = sms_core::decode_cp(payload);
    if (!cp) {
        return tl::unexpected("delivery report: " + cp.error());
    }
    if (cp->type != CpMessageType::Data) {
        return tl::unexpected(std::string("delivery report is not a CP-DATA"));
    }
    auto rp = sms_core::decode_rp(cp->rpdu);
    if (!rp) {
        return tl::unexpected("delivery report RPDU: " + rp.error());
    }
    if (rp->mti != RpMti::AckNetworkToMs && rp->mti != RpMti::ErrorNetworkToMs) {
        return tl::unexpected(std::string("delivery report is not an RP-ACK / RP-ERROR"));
    }
    if (rp->message_reference != message_reference) {
        return tl::unexpected("delivery report RP-MR " + std::to_string(rp->message_reference) +
                              " is not the RP-DATA's " + std::to_string(message_reference));
    }
    return *rp;
}

Bytes rp_reply_payload(const sms_core::CpMessage& received, const RpMessage& reply) {
    return sms_core::encode_cp(sms_core::make_cp_data_reply(received, sms_core::encode_rp(reply)));
}

} // namespace smsf
