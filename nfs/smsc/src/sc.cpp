#include "sc.hpp"

#include <algorithm>

#include "sms_core/sms.hpp"

namespace smsc {

namespace {

tl::unexpected<MoRefusal> refuse(int status, const char* cause, std::string detail) {
    return tl::unexpected<MoRefusal>(MoRefusal{status, cause, std::move(detail)});
}

bool all_digits(const std::string& s) {
    return !s.empty() && std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}

} // namespace

tl::expected<ParsedMo, MoRefusal> parse_mo(std::span<const std::uint8_t> payload) {
    if (payload.empty()) {
        return refuse(400, "SMS_PAYLOAD_MISSING", "the SMS payload is empty");
    }
    const auto cp = sms_core::decode_cp(payload);
    if (!cp) {
        return refuse(400, "SMS_PAYLOAD_ERROR", "CP layer: " + cp.error());
    }
    if (cp->type != sms_core::CpMessageType::Data) {
        return refuse(400, "SMS_PAYLOAD_ERROR", "the payload is not CP-DATA");
    }
    const auto rp = sms_core::decode_rp(cp->rpdu);
    if (!rp) {
        return refuse(400, "SMS_PAYLOAD_ERROR", "RP layer: " + rp.error());
    }
    if (rp->mti != sms_core::RpMti::DataMsToNetwork || !rp->user_data || rp->user_data->empty()) {
        return refuse(400, "SMS_PAYLOAD_ERROR", "the CP-DATA does not carry an MO RP-DATA");
    }
    const auto& tpdu = *rp->user_data;
    switch (sms_core::classify_tpdu(tpdu[0], sms_core::Direction::MsToSc)) {
        case sms_core::TpduType::Submit:
            break;
        case sms_core::TpduType::Command:
            return refuse(403, "FACILITY_NOT_SUPPORTED", "SMS-COMMAND is not supported by this SC");
        default:
            return refuse(400, "SMS_PAYLOAD_ERROR", "the RP-DATA does not carry an SMS-SUBMIT");
    }
    auto submit = decode_submit(tpdu);
    if (!submit) {
        return refuse(400, "SMS_PAYLOAD_ERROR", "SMS-SUBMIT: " + submit.error());
    }
    const std::uint8_t ton = (submit->destination_toa >> 4) & 0x07;
    if (ton != 0 && ton != 1) {
        return refuse(403,
                      "INVALID_SME_ADDRESS",
                      "TP-DA type of number " + std::to_string(ton) +
                          ": only international or unknown numbers are routed");
    }
    if (!all_digits(submit->destination_digits)) {
        return refuse(403, "INVALID_SME_ADDRESS", "TP-DA is not a digit string");
    }
    ParsedMo out;
    out.cp_ti_value = cp->ti_value;
    out.cp_ti_flag = cp->ti_flag;
    out.rp_message_reference = rp->message_reference;
    out.submit = std::move(*submit);
    return out;
}

std::optional<std::string> msisdn_digits(const std::string& gpsi) {
    constexpr std::string_view kPrefix = "msisdn-";
    if (!gpsi.starts_with(kPrefix)) {
        return std::nullopt;
    }
    auto digits = gpsi.substr(kPrefix.size());
    if (!all_digits(digits)) {
        return std::nullopt;
    }
    return digits;
}

QueuedMessage queued_message(const ParsedMo& mo,
                             const std::string& originator_supi,
                             const std::string& originator_gpsi,
                             std::chrono::system_clock::time_point now,
                             const ValidityPolicy& policy) {
    QueuedMessage q;
    q.originator_supi = originator_supi;
    q.originator_gpsi = originator_gpsi;
    q.recipient_gpsi = "msisdn-" + mo.submit.destination_digits;
    q.submit_mr = mo.submit.message_reference;
    q.received_at = now;
    const auto validity = std::min(relative_validity(mo.submit).value_or(policy.default_validity),
                                   policy.max_validity);
    q.expires_at = now + validity;
    DeliverFields d;
    d.originator_digits = msisdn_digits(originator_gpsi).value_or("");
    d.originator_toa = 0x91; // international, ISDN/telephone numbering plan (TS 23.040 9.1.2.5)
    d.protocol_identifier = mo.submit.protocol_identifier;
    d.data_coding_scheme = mo.submit.data_coding_scheme;
    d.scts = sms_core::encode_scts(now);
    d.user_data_header = mo.submit.user_data_header;
    d.reply_path = mo.submit.reply_path;
    d.user_data_length = mo.submit.user_data_length;
    d.user_data = mo.submit.user_data;
    q.deliver_tpdu = encode_deliver(d);
    return q;
}

Bytes submit_report(const ParsedMo& mo, std::chrono::system_clock::time_point received_at) {
    sms_core::RpMessage ack;
    ack.mti = sms_core::RpMti::AckNetworkToMs;
    ack.message_reference = mo.rp_message_reference;
    ack.user_data = sms_core::encode_submit_report_ack(sms_core::encode_scts(received_at));
    sms_core::CpMessage received;
    received.ti_flag = mo.cp_ti_flag;
    received.ti_value = mo.cp_ti_value;
    return sms_core::encode_cp(sms_core::make_cp_data_reply(received, sms_core::encode_rp(ack)));
}

} // namespace smsc
