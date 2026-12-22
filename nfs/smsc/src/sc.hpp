#pragma once

// The SMS-IWMSC + SMS-SC side of MO SMS (TS 23.540 5.2.2 steps 3-5, TS 23.040 clause 10.2):
// Niwmsc_SMService_MoForwardSm's payload in, the SC's report out. Pure functions -- the HTTP
// handler (main.cpp) does the I/O: the originator's GPSI from the UDM and the queue insert.
//
// Disclosed interpretations:
// - The vnd.3gpp.sms part is the UE's CP-DATA carrying RP-DATA (MS -> network) [SMS-SUBMIT], as
//   the SMSF sends it (ADR-0843); the report is CP-DATA in the reply direction carrying RP-ACK
//   [SMS-SUBMIT-REPORT]. TS 29.579 6.1.6.5.2 only says the part "may encode e.g. CP-DATA".
// - Only SMS-SUBMIT is taken. SMS-COMMAND (enquiry, cancel, ...) is refused 403
//   FACILITY_NOT_SUPPORTED (TS 29.579 table 6.1.7.3-1).
// - TP-DA must be international or unknown type of number: it is used as the recipient's E.164
//   MSISDN. Other types of number are refused 403 INVALID_SME_ADDRESS (no numbering-plan
//   conversion is configured).
// - The RP-DA (the SC address the UE used) is not checked: this SC answers for every address.
// - Not built: TP-SRR (no SMS-STATUS-REPORT is sent), TP-RD (duplicates are not detected),
//   absolute / enhanced TP-VP (the SC's default validity applies).

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tl/expected.hpp>

#include "tpdu.hpp"

namespace smsc {

// A refusal as TS 29.579 table 6.1.7.3-1 / TS 29.500 table 5.2.7.2-1 state it.
struct MoRefusal {
    int status = 400;
    std::string cause;
    std::string detail;
};

struct ParsedMo {
    std::uint8_t cp_ti_value = 0;
    bool cp_ti_flag = false;
    std::uint8_t rp_message_reference = 0;
    Submit submit;
};

tl::expected<ParsedMo, MoRefusal> parse_mo(std::span<const std::uint8_t> payload);

// The message as queued for delivery (store.hpp).
struct QueuedMessage {
    std::string originator_supi;
    std::string originator_gpsi;
    std::string recipient_gpsi;
    std::uint8_t submit_mr = 0;
    Bytes deliver_tpdu;
    std::chrono::system_clock::time_point received_at;
    std::chrono::system_clock::time_point expires_at;
};

struct ValidityPolicy {
    std::chrono::seconds default_validity{std::chrono::hours(72)};
    std::chrono::seconds max_validity{std::chrono::hours(24 * 7)};
};

// "msisdn-<digits>" -> "<digits>"; nullopt for any other GPSI (an External Identifier has no
// MSISDN to put in TP-OA).
std::optional<std::string> msisdn_digits(const std::string& gpsi);

// The SMS-DELIVER for the recipient and the queue row.
QueuedMessage queued_message(const ParsedMo& mo,
                             const std::string& originator_supi,
                             const std::string& originator_gpsi,
                             std::chrono::system_clock::time_point now,
                             const ValidityPolicy& policy);

// The SC's report: CP-DATA (reply direction of the UE's TI) carrying RP-ACK [SMS-SUBMIT-REPORT
// with TP-SCTS = when the SC took the message].
Bytes submit_report(const ParsedMo& mo, std::chrono::system_clock::time_point received_at);

} // namespace smsc
