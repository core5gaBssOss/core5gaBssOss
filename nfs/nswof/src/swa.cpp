#include "swa.hpp"

#include <algorithm>
#include <utility>

#include "diameter_core/dictionary.hpp"

namespace nswof {
namespace {

namespace dict = diameter_core::dictionary;
using diameter_core::Avp;
using diameter_core::AvpFlag::kMandatory;

constexpr std::uint32_t kUserName = 1;              // RFC 6733 8.14
constexpr std::uint32_t kSessionTimeout = 27;       // RFC 6733 8.13
constexpr std::uint32_t kProxyInfo = 284;           // RFC 6733 6.7.2
constexpr std::uint32_t kAuthRequestType = 274;     // RFC 6733 8.7
constexpr std::int32_t kAuthorizeAuthenticate = 3;  // RFC 6733 8.7
constexpr std::uint32_t kFailedAvp = 279;           // RFC 6733 7.5
constexpr std::uint32_t kEapPayload = 462;          // RFC 4072 4.1.1
constexpr std::uint32_t kEapMasterSessionKey = 464; // RFC 4072 4.1.3
constexpr std::uint32_t kAnTrusted = 1503;          // TS 29.273 5.2.3.9
constexpr std::int32_t kUntrusted = 1;              // TS 29.273 4.1.2.1.1
constexpr std::uint32_t k3gpp = 10415;

Avp make(std::uint32_t code, Bytes data, std::uint8_t flags = kMandatory) {
    Avp avp;
    avp.code = code;
    avp.flags = flags;
    avp.data = std::move(data);
    return avp;
}

Avp text_avp(std::uint32_t code, const std::string& value) {
    return make(code, diameter_core::encode_octet_string(value));
}

Avp number_avp(std::uint32_t code, std::uint32_t value) {
    return make(code, diameter_core::encode_unsigned32(value));
}

Avp group(std::uint32_t code, const std::vector<Avp>& members) {
    Bytes data;
    for (const auto& member : members) {
        diameter_core::encode_avp(data, member);
    }
    return make(code, std::move(data));
}

Avp our_application() {
    return group(dict::Avp::kVendorSpecificApplicationId,
                 {number_avp(dict::Avp::kVendorId, k3gpp),
                  number_avp(dict::Avp::kAuthApplicationId, kSwaApplication)});
}

} // namespace

std::string Message::text(std::uint32_t code) const {
    const auto* avp = diameter_core::find_avp(avps, code);
    return avp == nullptr ? std::string() : std::string(avp->data.begin(), avp->data.end());
}

std::optional<std::uint32_t> Message::number(std::uint32_t code) const {
    const auto* avp = diameter_core::find_avp(avps, code);
    return avp == nullptr ? std::nullopt : diameter_core::decode_unsigned32(avp->data);
}

Bytes encode(const Message& message) {
    Bytes body;
    for (const auto& avp : message.avps) {
        diameter_core::encode_avp(body, avp);
    }
    auto out =
        diameter_core::encode_header(message.header, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::optional<Message> decode(const Bytes& bytes) {
    std::size_t offset = 0;
    std::uint32_t length = 0;
    const auto header = diameter_core::decode_header(bytes, offset, length);
    if (!header || bytes.size() != offset + length) {
        return std::nullopt;
    }
    auto avps = diameter_core::decode_avps(
        Bytes(bytes.begin() + static_cast<std::ptrdiff_t>(offset), bytes.end()));
    if (!avps) {
        return std::nullopt;
    }
    return Message{.header = *header, .avps = std::move(*avps)};
}

std::optional<EapRequest> eap_request_of(const Message& request, Unusable& why) {
    for (const auto code :
         {dict::Avp::kSessionId, dict::Avp::kAuthApplicationId, kAuthRequestType, kEapPayload}) {
        if (diameter_core::find_avp(request.avps, code) == nullptr) {
            why = {.result = result::kMissingAvp, .missing_avp = code};
            return std::nullopt;
        }
    }
    EapRequest out{.session_id = request.text(dict::Avp::kSessionId),
                   .user_name = request.text(kUserName),
                   .eap = diameter_core::find_avp(request.avps, kEapPayload)->data};
    // TS 29.273 table 4.1.2.1/1: AUTHORIZE_AUTHENTICATE "shall be used in this case".
    if (request.number(kAuthRequestType) !=
            std::optional(static_cast<std::uint32_t>(kAuthorizeAuthenticate)) ||
        out.session_id.empty() || out.session_id.size() > 512) {
        why = {.result = result::kInvalidAvpValue, .missing_avp = 0};
        return std::nullopt;
    }
    return out;
}

Message answer_to(const Message& request, const Identity& self, std::uint32_t result_code) {
    Message out;
    out.header = request.header;
    out.header.flags &= diameter_core::CommandFlag::kProxiable;
    if (result_code / 1000 == 3) { // RFC 6733 7.1.3
        out.header.flags |= diameter_core::CommandFlag::kError;
    }
    if (const auto session = request.text(dict::Avp::kSessionId); !session.empty()) {
        out.avps.push_back(text_avp(dict::Avp::kSessionId, session));
    }
    out.avps.push_back(number_avp(dict::Avp::kResultCode, result_code));
    out.avps.push_back(text_avp(dict::Avp::kOriginHost, self.host));
    out.avps.push_back(text_avp(dict::Avp::kOriginRealm, self.realm));
    for (const auto& avp : request.avps) { // RFC 6733 6.2: in the same order
        if (avp.code == kProxyInfo && avp.vendor_id == 0) {
            out.avps.push_back(avp);
        }
    }
    return out;
}

Message missing_avp(const Message& request, const Identity& self, std::uint32_t code) {
    auto out = answer_to(request, self, result::kMissingAvp);
    // RFC 6733 7.5: an example of the missing AVP, its value being zeroes.
    out.avps.push_back(group(kFailedAvp, {make(code, Bytes(4, 0))}));
    return out;
}

Message
capabilities_answer(const Message& request, const Identity& self, std::uint32_t result_code) {
    auto out = answer_to(request, self, result_code);
    out.avps.push_back(
        make(dict::Avp::kHostIpAddress, diameter_core::encode_address_ipv4(self.ipv4)));
    out.avps.push_back(number_avp(dict::Avp::kVendorId, k3gpp));
    // RFC 6733 4.5: Product-Name never has the M bit.
    out.avps.push_back(make(
        dict::Avp::kProductName, diameter_core::encode_octet_string("core5gaBssOss NSWOF"), 0));
    out.avps.push_back(number_avp(dict::Avp::kSupportedVendorId, k3gpp));
    out.avps.push_back(our_application());
    return out;
}

bool has_our_application(const Message& request) {
    const auto ours = [](const std::vector<Avp>& avps) {
        return std::ranges::any_of(avps, [](const Avp& avp) {
            const auto value = avp.code == dict::Avp::kAuthApplicationId
                                   ? diameter_core::decode_unsigned32(avp.data)
                                   : std::nullopt;
            return value == std::optional(kSwaApplication) ||
                   value == std::optional(kRelayApplication);
        });
    };
    return ours(request.avps) || std::ranges::any_of(request.avps, [&](const Avp& avp) {
               const auto members = avp.code == dict::Avp::kVendorSpecificApplicationId
                                        ? diameter_core::decode_avps(avp.data)
                                        : std::nullopt;
               return members.has_value() && ours(*members);
           });
}

Message watchdog_request(const Identity& self, std::uint32_t hop_by_hop, std::uint32_t end_to_end) {
    Message out;
    out.header.flags = diameter_core::CommandFlag::kRequest;
    out.header.command_code = dict::Command::kDeviceWatchdog;
    out.header.hop_by_hop_id = hop_by_hop;
    out.header.end_to_end_id = end_to_end;
    out.avps = {text_avp(dict::Avp::kOriginHost, self.host),
                text_avp(dict::Avp::kOriginRealm, self.realm)};
    return out;
}

Message eap_answer(const Message& request, const Identity& self, const EapAnswer& answer) {
    auto out = answer_to(request, self, answer.result);
    if (answer.result / 1000 == 3) {
        return out; // RFC 6733 7.2: an error answer has none of the command's own AVPs
    }
    out.avps.push_back(number_avp(dict::Avp::kAuthApplicationId, kSwaApplication));
    out.avps.push_back(
        make(kAuthRequestType, diameter_core::encode_integer32(kAuthorizeAuthenticate)));
    if (!answer.user_name.empty()) {
        out.avps.push_back(text_avp(kUserName, answer.user_name));
    }
    if (!answer.eap.empty()) {
        out.avps.push_back(make(kEapPayload, answer.eap));
    }
    if (answer.result == result::kSuccess) {
        out.avps.push_back(make(kEapMasterSessionKey, answer.msk));
        if (answer.session_seconds > 0) {
            out.avps.push_back(number_avp(kSessionTimeout, answer.session_seconds));
        }
    }
    auto trusted = make(kAnTrusted,
                        diameter_core::encode_integer32(kUntrusted),
                        diameter_core::AvpFlag::kVendor | kMandatory);
    trusted.vendor_id = k3gpp;
    out.avps.push_back(std::move(trusted));
    return out;
}

} // namespace nswof
