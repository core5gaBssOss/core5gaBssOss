#pragma once

// The SC's own TPDU work (TS 23.040 clause 9.2): decode the SMS-SUBMIT a UE sent and build the
// SMS-DELIVER the recipient gets. sms_core decodes only the fields every NF relays on (TP-MTI,
// TP-MR, TP-DA); the SC alone needs TP-VP, TP-PID, TP-DCS and TP-UD, so they live here.

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace smsc {

using Bytes = std::vector<std::uint8_t>;

// TS 23.040 9.2.2.2 SMS-SUBMIT.
struct Submit {
    bool reject_duplicates = false;       // TP-RD, bit 2
    std::uint8_t validity_format = 0;     // TP-VPF, bits 4-3 (9.2.3.3)
    bool status_report_request = false;   // TP-SRR, bit 5
    bool user_data_header = false;        // TP-UDHI, bit 6
    bool reply_path = false;              // TP-RP, bit 7
    std::uint8_t message_reference = 0;   // TP-MR
    std::string destination_digits;       // TP-DA address value
    std::uint8_t destination_toa = 0x81;  // TP-DA type of address
    std::uint8_t protocol_identifier = 0; // TP-PID
    std::uint8_t data_coding_scheme = 0;  // TP-DCS
    Bytes validity_period;                // TP-VP, 0, 1 or 7 octets as TP-VPF says
    std::uint8_t user_data_length = 0;    // TP-UDL, as received (septets or octets per TP-DCS)
    Bytes user_data;                      // TP-UD, as received
};

tl::expected<Submit, std::string> decode_submit(std::span<const std::uint8_t> tpdu);

// TS 23.040 9.2.3.12.1: the relative TP-VP as a duration. Other formats -> nullopt (the SC's
// default applies).
std::optional<std::chrono::seconds> relative_validity(const Submit& s);

// TS 23.040 9.2.2.1 SMS-DELIVER: TP-OA = the originator's MSISDN (international), TP-PID,
// TP-DCS, TP-UDL, TP-UD and TP-UDHI / TP-RP from the SMS-SUBMIT; TP-SCTS when the SC took it.
struct DeliverFields {
    std::string originator_digits;
    std::uint8_t originator_toa = 0x91;
    bool more_messages_to_send = false; // TP-MMS bit 2 is 0 when more are waiting (9.2.3.2)
    bool status_report_indication = false;
    std::uint8_t protocol_identifier = 0;
    std::uint8_t data_coding_scheme = 0;
    Bytes scts; // 7 octets (sms_core::encode_scts)
    bool user_data_header = false;
    bool reply_path = false;
    std::uint8_t user_data_length = 0;
    Bytes user_data;
};

Bytes encode_deliver(const DeliverFields& d);

} // namespace smsc
