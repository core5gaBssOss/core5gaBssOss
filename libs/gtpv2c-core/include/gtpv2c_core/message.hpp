#pragma once

// GTPv2-C messages and information elements, TS 29.274 V19.6.0, as far as N26 needs them
// (ADR-0930). A decoder takes any octets from the network: it never reads past them, and says
// nullopt instead.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gtpv2c {

using Bytes = std::vector<std::uint8_t>;
using Ipv4 = std::array<std::uint8_t, 4>;

inline constexpr std::uint16_t kPort = 2123; // 4.2.1.1

// Table 6.1-1.
enum class MessageType : std::uint8_t {
    EchoRequest = 1,
    EchoResponse = 2,
    VersionNotSupportedIndication = 3,
    ContextRequest = 130,
    ContextResponse = 131,
    ContextAcknowledge = 132,
};

// Table 8.1-1.
enum class IeType : std::uint8_t {
    Imsi = 1,
    Cause = 2,
    Recovery = 3,
    Indication = 77,
    RatType = 82,
    ServingNetwork = 83,
    FTeid = 87,
    MmContextEps = 107,
    CompleteRequestMessage = 116,
    Guti = 117,
    CiotSupport = 194,
};

// Table 8.4-1.
enum class Cause : std::uint8_t {
    RequestAccepted = 16,
    ContextNotFound = 64,
    InvalidLength = 67,
    MandatoryIeIncorrect = 69,
    MandatoryIeMissing = 70,
    DeniedInRat = 82,
    UserAuthenticationFailed = 92,
    RequestRejected = 94,
    ImsiNotKnown = 96,
    ConditionalIeMissing = 103,
};

struct Ie {
    IeType type{};
    std::uint8_t instance = 0; // 4 bits
    Bytes value;
    bool operator==(const Ie&) const = default;
};

struct Message {
    MessageType type{};
    std::optional<std::uint32_t> teid; // absent only in Echo and Version Not Supported Indication
    std::uint32_t sequence = 0;        // 24 bits
    std::vector<Ie> ies;
    bool operator==(const Message&) const = default;
};

Bytes encode(const Message& message);

struct DecodeError {
    // 7.7.2: a peer with another version is told with a Version Not Supported Indication.
    bool other_version = false;
};
struct Decoded {
    std::optional<Message> message;
    DecodeError error;
};
Decoded decode(std::span<const std::uint8_t> datagram);

const Ie* find(const Message& message, IeType type, std::uint8_t instance = 0);

// 8.3, 8.4, 8.5, 8.22, 8.46, 8.47, 8.18.
std::optional<Bytes> encode_imsi(const std::string& digits); // at most 15
std::optional<std::string> decode_imsi(const Bytes& value);
Bytes encode_cause(Cause cause);
std::optional<Cause> decode_cause(const Bytes& value);

inline constexpr std::uint8_t kInterfaceN26Mme = 12, kInterfaceN26Amf = 40;
struct FTeid {
    std::uint8_t interface_type = 0;
    std::uint32_t teid = 0;
    Ipv4 ipv4{};
    bool operator==(const FTeid&) const = default;
};
Bytes encode_f_teid(const FTeid& f_teid);
std::optional<FTeid> decode_f_teid(const Bytes& value); // nullopt without an IPv4 address

struct Guti {
    std::array<std::uint8_t, 3> plmn{}; // as encoded: MCC and MNC digits, TS 24.008 10.5.1.13
    std::uint16_t mme_group_id = 0;
    std::uint8_t mme_code = 0;
    std::uint32_t m_tmsi = 0;
    bool operator==(const Guti&) const = default;
};
Bytes encode_guti(const Guti& guti);
std::optional<Guti> decode_guti(const Bytes& value);

// The whole NAS message of the UE. `attach`: an ATTACH REQUEST, else a TRACKING AREA UPDATE
// REQUEST.
struct CompleteRequest {
    bool attach = false;
    Bytes nas;
};
Bytes encode_complete_request(const CompleteRequest& request);
std::optional<CompleteRequest> decode_complete_request(const Bytes& value);

// Indication, octet 6 bit 1: the new system has authenticated the UE or verified its request.
Bytes encode_indication_msv();
bool indication_msv(const Bytes& value);
// CIoT Optimizations Support Indication, octet 5 bit 3: Attach without PDN connection.
Bytes encode_attach_without_pdn();
bool attach_without_pdn(const Bytes& value);

} // namespace gtpv2c
