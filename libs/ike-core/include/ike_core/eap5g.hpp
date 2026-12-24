#pragma once

#include <array>

#include "ike_core/message.hpp"

// EAP (RFC 3748 clause 4) and the method EAP-5G (TS 24.502 V19.4.0 9.3.2), GRE (9.3.3), the NAS
// message envelope (9.4) and 5G_QOS_INFO (9.3.1.1).
namespace ike::eap {

enum Code : std::uint8_t { kRequest = 1, kResponse = 2, kSuccess = 3, kFailure = 4 };
inline constexpr std::uint8_t kTypeIdentity = 1, kTypeExpanded = 254;

struct Packet {
    std::uint8_t code = 0, identifier = 0;
    std::uint8_t type = 0; // 0 in a Success or a Failure
    Bytes data;            // after the type
};
std::optional<Packet> parse(View data);
Bytes result(std::uint8_t code, std::uint8_t identifier); // Success or Failure

enum MessageId : std::uint8_t { kStart = 1, kNas = 2, kNotification = 3, kStop = 4 };
struct AnParameters { // 9.3.2.2.2: the values as they came, those that are there
    std::optional<Bytes> guami, plmn, nssai, ue_identity;
    std::optional<std::uint8_t> cause;
};
struct FiveG {
    std::uint8_t id = 0;
    AnParameters an;
    Bytes nas; // empty unless the message is 5G-NAS
};
// A response of the phone; nothing when it is another method or malformed.
std::optional<FiveG> parse_5g(const Packet& packet);

Bytes start(std::uint8_t identifier);
Bytes nas(std::uint8_t identifier, View message);
Bytes notification(std::uint8_t identifier, std::uint32_t tngf_ipv4); // 9.3.2.2.5
// The phone's side, for tests.
Bytes nas_response(std::uint8_t identifier, View an_parameters, View message);
Bytes empty_response(std::uint8_t identifier, std::uint8_t message_id);

struct QosInfo {
    std::uint8_t pdu_session = 0;
    std::vector<std::uint8_t> qfis;
    bool default_sa = false;
    // Additional QoS Information, one per flow; mandatory in trusted access.
    struct Characteristics {
        std::uint8_t resource_type = 2; // 0 GBR, 1 delay-critical GBR, 2 non-GBR
        std::uint8_t priority = 80;
        std::uint16_t delay_budget_half_ms = 600;
        std::uint8_t error_scalar = 1, error_exponent = 6;
        std::uint16_t averaging_window_half_ms = 4000;
        std::uint16_t burst_octets = 0;
        std::uint64_t gfbr_dl = 0, gfbr_ul = 0, mfbr_dl = 0, mfbr_ul = 0; // bit/s
    };
    std::optional<Characteristics> additional;
};
Bytes qos_info(const QosInfo& info); // the notification data

// 9.3.3. The key carries the QFI and the RQI.
inline constexpr std::size_t kGreSize = 8;
std::array<std::uint8_t, kGreSize> gre(std::uint8_t qfi, bool rqi);
std::optional<std::uint8_t> gre_qfi(View packet); // nothing: not such a packet

} // namespace ike::eap
