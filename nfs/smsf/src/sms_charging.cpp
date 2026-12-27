#include "sms_charging.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

namespace smsf {

using nlohmann::json;

namespace {

// The sMSresult of an SMS whose outcome is not known: TS 24.011 table 8.4 #41, Temporary failure.
constexpr std::uint8_t kOutcomeUnknown = 41;

// The digits of an RP address: TON/NPI octet, then semi-octets, 0xF as filler.
std::string rp_address_digits(const sms_core::Bytes& address) {
    static constexpr std::string_view kDigits = "0123456789*#abc";
    std::string out;
    for (std::size_t i = 1; i < address.size(); ++i) {
        for (const int nibble : {address[i] & 0x0F, address[i] >> 4}) {
            if (nibble < 0x0F) {
                out.push_back(kDigits[static_cast<std::size_t>(nibble)]);
            }
        }
    }
    return out;
}

bool international_number(const sms_core::TpAddress& address) {
    return address.type_of_number() == 0b001 && address.digits.size() >= 5 &&
           address.digits.size() <= 15 &&
           std::all_of(address.digits.begin(), address.digits.end(), [](char c) {
               return c >= '0' && c <= '9';
           });
}

// A short code or a national number. (An alphanumeric one has no digits and is left out.)
json other_address(const sms_core::TpAddress& address) {
    return json{{"sMaddressType", "OTHER"}, {"sMaddressData", address.digits}};
}

} // namespace

std::optional<std::uint8_t> data_coding_scheme_of(std::span<const std::uint8_t> tpdu, bool submit) {
    // TS 23.040 9.2.2.2 SMS-SUBMIT: first octet, TP-MR, TP-DA, TP-PID, TP-DCS;
    // 9.2.2.1 SMS-DELIVER: first octet, TP-OA, TP-PID, TP-DCS.
    const std::size_t address_at = submit ? 2 : 1;
    if (tpdu.size() <= address_at) {
        return std::nullopt;
    }
    std::size_t consumed = 0;
    if (!sms_core::decode_tp_address(tpdu.subspan(address_at), consumed)) {
        return std::nullopt;
    }
    const std::size_t dcs_at = address_at + consumed + 1;
    return dcs_at < tpdu.size() ? std::optional<std::uint8_t>(tpdu[dcs_at]) : std::nullopt;
}

json sms_charging_information(const ChargedSms& sms, std::optional<std::uint8_t> failure) {
    json info = json::object();
    json served = json::object();
    json other = json::object();
    if (sms.gpsi) {
        served[sms.mobile_originated ? "originatorGPSI" : "recipientGPSI"] = *sms.gpsi;
    }
    if (sms.other_party && !sms.other_party->digits.empty()) {
        if (international_number(*sms.other_party)) {
            other[sms.mobile_originated ? "recipientGPSI" : "originatorGPSI"] =
                "msisdn-" + sms.other_party->digits;
        } else if (sms.mobile_originated) {
            other["recipientOtherAddresses"] =
                json::array({{{"recipientAddressInfo", other_address(*sms.other_party)}}});
        } else {
            other["originatorOtherAddress"] = other_address(*sms.other_party);
        }
    }
    auto& originator = sms.mobile_originated ? served : other;
    auto& recipient = sms.mobile_originated ? other : served;
    if (sms.mobile_originated) {
        originator["sMOriginatorInterface"] = json{{"interfaceType", "MOBILE_ORIGINATING"}};
    } else {
        recipient["sMDestinationInterface"] = json{{"interfaceType", "MOBILE_TERMINATING"}};
    }
    if (!originator.empty()) {
        info["originatorInfo"] = originator;
    }
    if (!recipient.empty()) {
        info["recipientInfo"] = json::array({recipient});
    }
    if (sms.pei) {
        info["userEquipmentInfo"] = *sms.pei;
    }
    if (sms.user_location) {
        info["userLocationinfo"] = *sms.user_location;
    }
    if (sms.ue_time_zone) {
        info["uetimeZone"] = *sms.ue_time_zone;
    }
    if (sms.rat_type) {
        info["rATType"] = *sms.rat_type;
    }
    if (const auto sc = rp_address_digits(sms.service_centre); !sc.empty()) {
        info["sMSCAddress"] = sc;
    }
    if (sms.data_coding_scheme) {
        info["sMDataCodingScheme"] = *sms.data_coding_scheme;
    }
    info["sMMessageType"] = sms.mobile_originated ? "SUBMISSION" : "DELIVERY";
    if (sms.message_reference) {
        info["messageReference"] = std::to_string(*sms.message_reference);
    }
    if (failure) {
        info["sMSresult"] =
            *failure; // "the result of the attempted SM transaction, if unsuccessful"
    }
    return info;
}

namespace {

// TS 32.274 table 6.2a.1.2.1.1. No Multiple Unit Usage: that is for more than one SMS.
json service_part(const ChargedSms& sms, std::optional<std::uint8_t> failure) {
    return json{{"sMSChargingInformation", sms_charging_information(sms, failure)}};
}

} // namespace

SmsCharging::SmsCharging(ChargingPolicy policy,
                         std::string smsf_instance_id,
                         json plmn_id,
                         sbi_core::http2::TlsConfig tls)
    : policy_(std::move(policy)), client_(policy_.client,
                                          {.node_functionality = "SMSF",
                                           .instance_id = std::move(smsf_instance_id),
                                           .plmn_id = std::move(plmn_id)},
                                          std::move(tls)) {}

tl::expected<ChargingTicket, ChargingRefusal> SmsCharging::authorize(const ChargedSms& sms) {
    if (sms.mobile_originated ? !policy_.charge_mo : !policy_.charge_mt) {
        return ChargingTicket{};
    }
    auto ticket = client_.authorize({.mode = policy_.mode,
                                     .subscriber = sms.supi,
                                     .asked = service_part(sms, std::nullopt),
                                     .unknown = service_part(sms, kOutcomeUnknown),
                                     .key = {}});
    if (!ticket) {
        return tl::unexpected(ticket.error());
    }
    return ChargingTicket{.sms = sms, .ticket = std::move(*ticket)};
}

void SmsCharging::report(const ChargingTicket& ticket, std::optional<std::uint8_t> failure) {
    if (ticket.sms) {
        client_.report(ticket.ticket, service_part(*ticket.sms, failure));
    }
}

} // namespace smsf
