#pragma once

#include <cstdint>
#include <optional>

#include "nas_5gsm_codec.hpp"

// ADR-0655: the SMF's choice of PDU session type, TS 23.501 V19.8.0 5.8.2.2.1 and TS 24.501
// V19.8.0 6.4.1.3, on the DNN configuration only (whether the DNN has an IPv4 pool and an IPv6
// prefix pool; the subscription's allowed types are not read, disclosed in ADR-0655).
//
//   requested IPv4v6: "the SMF selects either PDU Session Type "IPv4" or "IPv6" or "IPv4v6" based
//     on DNN configuration". When the DNN is limited to one version, the Accept carries 5GSM cause
//     #50 "PDU session type IPv4 only allowed" or #51 "PDU session type IPv6 only allowed"
//     (24.501 6.4.1.3).
//   requested IPv4 or IPv6: "the requested IP version is supported by the DNN the SMF selects the
//     requested PDU Session type". When the DNN supports only the other version, the session is
//     rejected with #51 or #50 (both in the 6.4.1.4.1 list of reject causes).
//   no PDU session type IE: the DNN's type, IPv4 first.
//   Unstructured, Ethernet or a reserved value: rejected with #28 "unknown PDU session type"; this
//     SMF builds IP sessions only.
//
// A DNN with neither pool selects IPv4, whose allocation then fails with #26, as before ADR-0655.
namespace smf {

inline constexpr std::uint8_t kSmCauseUnknownPduSessionType = 28; // TS 24.501 9.11.4.2
inline constexpr std::uint8_t kSmCauseIpv4OnlyAllowed = 50;       // TS 24.501 9.11.4.2
inline constexpr std::uint8_t kSmCauseIpv6OnlyAllowed = 51;       // TS 24.501 9.11.4.2

struct PduSessionTypeSelection {
    std::uint8_t selected = nas5gsm::kPduSessionTypeIpv4;
    std::optional<std::uint8_t> accept_cause; // #50/#51 in the Accept
    std::optional<std::uint8_t> reject_cause; // set: reject instead of accepting
};

inline PduSessionTypeSelection
select_pdu_session_type(std::optional<std::uint8_t> requested, bool dnn_ipv4, bool dnn_ipv6) {
    using namespace nas5gsm;
    PduSessionTypeSelection out;
    if (!requested.has_value()) {
        out.selected = !dnn_ipv4 && dnn_ipv6 ? kPduSessionTypeIpv6 : kPduSessionTypeIpv4;
        return out;
    }
    switch (*requested) {
        case kPduSessionTypeIpv4:
            if (!dnn_ipv4 && dnn_ipv6) {
                out.reject_cause = kSmCauseIpv6OnlyAllowed;
            }
            out.selected = kPduSessionTypeIpv4;
            return out;
        case kPduSessionTypeIpv6:
            if (!dnn_ipv6 && dnn_ipv4) {
                out.reject_cause = kSmCauseIpv4OnlyAllowed;
            }
            out.selected = kPduSessionTypeIpv6;
            return out;
        case kPduSessionTypeIpv4v6:
            if (dnn_ipv4 && dnn_ipv6) {
                out.selected = kPduSessionTypeIpv4v6;
            } else if (dnn_ipv6) {
                out.selected = kPduSessionTypeIpv6;
                out.accept_cause = kSmCauseIpv6OnlyAllowed;
            } else {
                out.selected = kPduSessionTypeIpv4;
                if (dnn_ipv4) {
                    out.accept_cause = kSmCauseIpv4OnlyAllowed;
                }
            }
            return out;
        default:
            out.reject_cause = kSmCauseUnknownPduSessionType;
            return out;
    }
}

} // namespace smf
