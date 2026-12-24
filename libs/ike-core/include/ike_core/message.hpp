#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

// The messages of IKEv2, RFC 7296 clause 3, as far as TS 24.502 V19.4.0 clause 7 uses them.
namespace ike {

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

inline constexpr std::size_t kHeaderSize = 28;

enum Exchange : std::uint8_t { // RFC 7296 3.1
    kIkeSaInit = 34,
    kIkeAuth = 35,
    kCreateChildSa = 36,
    kInformational = 37,
};
inline constexpr std::uint8_t kFlagInitiator = 0x08;
inline constexpr std::uint8_t kFlagResponse = 0x20;

enum PayloadType : std::uint8_t { // RFC 7296 3.2
    kNone = 0,
    kSa = 33,
    kKe = 34,
    kIdI = 35,
    kIdR = 36,
    kCert = 37,
    kCertReq = 38,
    kAuth = 39,
    kNonce = 40,
    kNotify = 41,
    kDelete = 42,
    kVendor = 43,
    kTsI = 44,
    kTsR = 45,
    kEncrypted = 46,
    kConfig = 47,
    kEap = 48,
};

enum NotifyType : std::uint16_t {
    // RFC 7296 3.10.1
    kUnsupportedCriticalPayload = 1,
    kInvalidSyntax = 7,
    kNoProposalChosen = 14,
    kInvalidKePayload = 17,
    kAuthenticationFailed = 24,
    kNoAdditionalSas = 35,
    kInternalAddressFailure = 36,
    kTsUnacceptable = 38,
    kTemporaryFailure = 43,
    kChildSaNotFound = 44,
    kNatDetectionSourceIp = 16388,
    kNatDetectionDestinationIp = 16389,
    kCookie = 16390,
    kSignatureHashAlgorithms = 16431, // RFC 7427 4
    // TS 24.502 9.2.4.2 and 9.2.4.3
    kCongestion = 15500,
    kNoResourcesOverN3gpp = 15501,
    k5gQosInfo = 55501,
    kNasIp4Address = 55502,
    kUpIp4Address = 55504,
    kNasTcpPort = 55506,
    kBackoffTimer = 55507,
    kUpSaInfo = 55508,
};

struct Header {
    std::uint64_t spi_i = 0, spi_r = 0;
    std::uint8_t next = 0, exchange = 0, flags = 0;
    std::uint32_t id = 0;
    bool response() const { return flags & kFlagResponse; }
    bool from_initiator() const { return flags & kFlagInitiator; }
};

struct Payload {
    std::uint8_t type = 0;
    Bytes body;
    bool critical = false;
};

enum class Parse { Ok, Malformed, OtherVersion };
// The header and the payloads. An Encrypted payload is the last one; `inner` is the type of the
// first payload in it.
struct Message {
    Header header;
    std::vector<Payload> payloads;
    std::uint8_t inner = 0;
    const Payload* find(std::uint8_t type) const;
};
Parse parse(View datagram, Message& out);
std::optional<std::vector<Payload>> parse_payloads(std::uint8_t first, View data);
const Payload* find(const std::vector<Payload>& payloads, std::uint8_t type);
Bytes encode_payloads(const std::vector<Payload>& payloads);
Bytes encode_header(const Header& header, std::size_t body_size);
Bytes encode(Header header, const std::vector<Payload>& payloads);

enum TransformType : std::uint8_t { kEncr = 1, kPrf = 2, kInteg = 3, kDh = 4, kEsn = 5 };
struct Transform {
    std::uint8_t type = 0;
    std::uint16_t id = 0;
    std::optional<std::uint16_t> key_bits;
    bool operator==(const Transform&) const = default;
};
inline constexpr std::uint8_t kProtocolIke = 1, kProtocolEsp = 3;
struct Proposal {
    std::uint8_t number = 1, protocol = 0;
    Bytes spi;
    std::vector<Transform> transforms;
};
Payload sa(const std::vector<Proposal>& proposals);
std::optional<std::vector<Proposal>> parse_sa(View body);

Payload ke(std::uint16_t group, View value);
std::optional<std::pair<std::uint16_t, Bytes>> parse_ke(View body);

struct Notify {
    std::uint8_t protocol = 0;
    Bytes spi;
    std::uint16_t type = 0;
    Bytes data;
};
Payload notify(std::uint16_t type, View data = {}, std::uint8_t protocol = 0, View spi = {});
std::optional<Notify> parse_notify(View body);
std::optional<Notify> find_notify(const std::vector<Payload>& payloads, std::uint16_t type);
// The first notification that reports an error (a type below 16384), if any.
std::optional<std::uint16_t> error_in(const std::vector<Payload>& payloads);

enum IdType : std::uint8_t { kIdIpv4 = 1, kIdFqdn = 2, kIdRfc822 = 3, kIdKeyId = 11 };
Bytes id_body(std::uint8_t type, std::string_view value);

Payload auth(std::uint8_t method, View data);
std::optional<std::pair<std::uint8_t, Bytes>> parse_auth(View body);

enum ConfigType : std::uint8_t { kCfgRequest = 1, kCfgReply = 2 };
enum ConfigAttribute : std::uint16_t { kInternalIp4Address = 1, kInternalIp4Netmask = 2 };
struct Config {
    std::uint8_t type = 0;
    std::vector<std::pair<std::uint16_t, Bytes>> attributes;
    const Bytes* find(std::uint16_t attribute) const;
};
Payload config(const Config& value);
std::optional<Config> parse_config(View body);

// One IPv4 range, RFC 7296 3.13.1. Addresses are in host order.
struct TrafficSelector {
    std::uint8_t protocol = 0; // 0: any
    std::uint16_t port_from = 0, port_to = 65535;
    std::uint32_t from = 0, to = 0xFFFFFFFF;
};
Payload traffic_selectors(std::uint8_t type, const std::vector<TrafficSelector>& selectors);
// IPv6 selectors are left out of the answer.
std::optional<std::vector<TrafficSelector>> parse_traffic_selectors(View body);

Payload delete_ike();
Payload delete_esp(const std::vector<std::uint32_t>& spis);
struct Delete {
    std::uint8_t protocol = 0;
    std::vector<std::uint32_t> spis; // ESP only
};
std::optional<Delete> parse_delete(View body);

void put16(Bytes& out, std::uint16_t v);
void put32(Bytes& out, std::uint32_t v);
void put64(Bytes& out, std::uint64_t v);
std::uint16_t get16(View data, std::size_t at);
std::uint32_t get32(View data, std::size_t at);
std::uint64_t get64(View data, std::size_t at);

} // namespace ike
