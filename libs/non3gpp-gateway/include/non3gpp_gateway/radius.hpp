#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ike_core/crypto.hpp"

// RADIUS between a trusted access point and the TNGF. 3GPP leaves this interface (Ta) open (TS
// 24.502 7.3A.1); Wi-Fi access points speak RFC 2865 with EAP (RFC 3579) and take the key from the
// attributes of RFC 2548. And the client's side of the NSSAAF towards an AAA server (TS 29.561
// clause 16, ADR-0907).
namespace non3gpp::radius {

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

enum Code : std::uint8_t {
    kAccessRequest = 1,
    kAccessAccept = 2,
    kAccessReject = 3,
    kAccessChallenge = 11,
    kDisconnectRequest = 40, // RFC 5176
    kDisconnectAck = 41,
    kDisconnectNak = 42
};

// The sub-attribute 3GPP-S-NSSAI, TS 29.561 16.3.1.
struct SliceId {
    std::uint8_t sst = 0;
    std::optional<std::array<std::uint8_t, 3>> sd;
    bool operator==(const SliceId&) const = default;
};

struct Request {
    std::uint8_t identifier = 0;
    std::array<std::uint8_t, 16> authenticator{};
    std::string user_name, calling_station, called_station;
    Bytes state, eap;
    std::vector<Bytes> proxy_state;
};
// Nothing when it is not an Access-Request with EAP and a right Message-Authenticator.
std::optional<Request> parse_request(View datagram, View secret);

// `recv_key`: in an Accept, the first 32 octets of the MSK, sent as MS-MPPE-Recv-Key, and
// `send_key`, the next 32, as MS-MPPE-Send-Key.
struct Answer {
    std::uint8_t code = kAccessChallenge;
    Bytes eap, state;
    View recv_key, send_key;
    std::string user_name = {}; // who it was, RFC 2865 5.1
};
Bytes answer(const Request& request, const Answer& answer, View secret);

// An Access-Request. What is empty is left out.
struct AccessRequest {
    std::uint8_t identifier = 0;
    Bytes eap, state;
    std::string user_name, calling_station, called_station, nas_identifier;
    std::string external_identifier; // sub-attribute 28 of TS 29.561 11.3.1
    std::optional<SliceId> slice;
};
Bytes access_request(const AccessRequest& request,
                     View secret,
                     std::array<std::uint8_t, 16>& authenticator);

// For the access point's side in tests.
Bytes access_request(std::uint8_t identifier,
                     View eap,
                     View state,
                     const std::string& calling_station,
                     const std::string& called_station,
                     View secret,
                     std::array<std::uint8_t, 16>& authenticator);
struct Received {
    std::uint8_t code = 0;
    Bytes eap, state, recv_key, send_key;
    std::string user_name;
};
std::optional<Received>
parse_answer(View datagram, const std::array<std::uint8_t, 16>& authenticator, View secret);

// RFC 5176: an AAA server takes back what it has granted.
struct DisconnectRequest {
    std::uint8_t identifier = 0;
    std::array<std::uint8_t, 16> authenticator{};
    std::string calling_station, external_identifier;
    std::optional<SliceId> slice;
    std::optional<std::uint32_t> event_timestamp;
    std::vector<Bytes> proxy_state;
};
// Nothing when it is not a Disconnect-Request made with `secret`.
std::optional<DisconnectRequest> parse_disconnect_request(View datagram, View secret);
Bytes disconnect_request(const DisconnectRequest& request, View secret);
// ACK, or NAK with an Error-Cause (RFC 5176 3.5).
Bytes disconnect_answer(const DisconnectRequest& request,
                        std::optional<std::uint32_t> error_cause,
                        View secret);

} // namespace non3gpp::radius
