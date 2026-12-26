#pragma once

// ADR-0912: the messages of SWa' (TS 29.273 V19 clauses 4.1.2.5 and 4.2), Diameter between a WLAN
// access network and the NSWOF. The application is the one of STa and SWa. RFC 6733, RFC 4072.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "diameter_core/avp.hpp"
#include "diameter_core/header.hpp"

namespace nswof {

using Bytes = std::vector<std::uint8_t>;

inline constexpr std::uint32_t kSwaApplication = 16777250; // TS 29.273 5.2.1
inline constexpr std::uint32_t kRelayApplication = 0xFFFFFFFF;
inline constexpr std::uint32_t kEapCommand = 268; // RFC 4072 3.1

// Result-Code, RFC 6733 7.1 and RFC 4072 4.2.
namespace result {
inline constexpr std::uint32_t kMultiRoundAuth = 1001;
inline constexpr std::uint32_t kSuccess = 2001;
inline constexpr std::uint32_t kCommandUnsupported = 3001;
inline constexpr std::uint32_t kUnableToDeliver = 3002;
inline constexpr std::uint32_t kRealmNotServed = 3003;
inline constexpr std::uint32_t kTooBusy = 3004;
inline constexpr std::uint32_t kApplicationUnsupported = 3007;
inline constexpr std::uint32_t kUnknownPeer = 3010;
inline constexpr std::uint32_t kAuthenticationRejected = 4001;
inline constexpr std::uint32_t kUnknownSession = 5002;
inline constexpr std::uint32_t kInvalidAvpValue = 5004;
inline constexpr std::uint32_t kMissingAvp = 5005;
inline constexpr std::uint32_t kNoCommonApplication = 5010;
inline constexpr std::uint32_t kUnableToComply = 5012;
} // namespace result

struct Message {
    diameter_core::Header header;
    std::vector<diameter_core::Avp> avps;

    [[nodiscard]] bool is_request() const {
        return (header.flags & diameter_core::CommandFlag::kRequest) != 0;
    }
    [[nodiscard]] std::string text(std::uint32_t code) const; // "" when it is not there
    [[nodiscard]] std::optional<std::uint32_t> number(std::uint32_t code) const;
};

Bytes encode(const Message& message);
std::optional<Message> decode(const Bytes& bytes);

struct Identity { // of this NSWOF
    std::string host;
    std::string realm;
    std::uint32_t ipv4 = 0; // host order
};

// What a DIAMETER-EAP-Request brings.
struct EapRequest {
    std::string session_id;
    std::string user_name; // "" when it is not there
    Bytes eap;
};
// Else the Result-Code to answer with, and which AVP is missing.
struct Unusable {
    std::uint32_t result = 0;
    std::uint32_t missing_avp = 0;
};
std::optional<EapRequest> eap_request_of(const Message& request, Unusable& why);

// The answer without more than RFC 6733 6.2 wants; 3xxx codes set the E bit.
Message answer_to(const Message& request, const Identity& self, std::uint32_t result_code);
Message missing_avp(const Message& request, const Identity& self, std::uint32_t code);
// RFC 6733 5.3. `result_code`: kSuccess, kUnknownPeer or kNoCommonApplication.
Message
capabilities_answer(const Message& request, const Identity& self, std::uint32_t result_code);
// Whether a CAPABILITIES-EXCHANGE-Request has our application, or is from a relay.
bool has_our_application(const Message& request);
Message watchdog_request(const Identity& self, std::uint32_t hop_by_hop, std::uint32_t end_to_end);

struct EapAnswer {
    std::uint32_t result = result::kUnableToComply;
    Bytes eap = {}; // empty: none
    Bytes msk = {}; // with kSuccess
    std::string user_name = {};
    std::uint32_t session_seconds = 0; // 0: no limit; with kSuccess
};
Message eap_answer(const Message& request, const Identity& self, const EapAnswer& answer);

} // namespace nswof
