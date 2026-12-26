#include "non3gpp_gateway/radius.hpp"

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace non3gpp::radius {
namespace {

// RFC 2865 5, RFC 3579 3.
constexpr std::uint8_t kUserName = 1, kState = 24, kVendorSpecific = 26, kCalledStation = 30,
                       kCallingStation = 31, kNasIdentifier = 32, kProxyState = 33,
                       kEventTimestamp = 55, kEapMessage = 79, kMessageAuthenticator = 80,
                       kErrorCause = 101;
constexpr std::uint32_t k3gpp = 10415; // TS 29.561 11.3.1
constexpr std::uint8_t k3gppExternalIdentifier = 28, k3gppSNssai = 200;
constexpr std::uint32_t kMicrosoft = 311;                    // RFC 2548 2
constexpr std::uint8_t kMppeSendKey = 16, kMppeRecvKey = 17; // RFC 2548 2.4.2, 2.4.3
constexpr std::size_t kHeader = 20, kMaxSize = 4096;

Bytes md5(std::initializer_list<View> parts) {
    const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),
                                                                      EVP_MD_CTX_free);
    Bytes out(16);
    bool ok = ctx && EVP_DigestInit_ex(ctx.get(), EVP_md5(), nullptr) == 1;
    for (const auto part : parts) {
        ok = ok && EVP_DigestUpdate(ctx.get(), part.data(), part.size()) == 1;
    }
    if (!ok || EVP_DigestFinal_ex(ctx.get(), out.data(), nullptr) != 1) {
        throw std::runtime_error("OpenSSL: MD5");
    }
    return out;
}
Bytes hmac_md5(View key, View data) {
    Bytes out(16);
    unsigned size = 0;
    if (HMAC(EVP_md5(),
             key.data(),
             static_cast<int>(key.size()),
             data.data(),
             data.size(),
             out.data(),
             &size) == nullptr) {
        throw std::runtime_error("OpenSSL: HMAC-MD5");
    }
    return out;
}

void attribute(Bytes& out, std::uint8_t type, View value) {
    out.push_back(type);
    out.push_back(static_cast<std::uint8_t>(value.size() + 2));
    out.insert(out.end(), value.begin(), value.end());
}
View view(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}
void eap_attributes(Bytes& out, View eap) { // RFC 3579 3.1: 253 octets in each
    while (!eap.empty()) {
        const auto piece = eap.first(std::min<std::size_t>(eap.size(), 253));
        attribute(out, kEapMessage, piece);
        eap = eap.subspan(piece.size());
    }
}

// Calls `use` with each attribute's type, its value and where the value starts.
template <typename Use> bool each(View datagram, Use use) {
    if (datagram.size() < kHeader || datagram.size() > kMaxSize ||
        ike::get16(datagram, 2) != datagram.size()) {
        return false;
    }
    for (std::size_t at = kHeader; at < datagram.size();) {
        if (datagram.size() - at < 2 || datagram[at + 1] < 2 ||
            datagram[at + 1] > datagram.size() - at) {
            return false;
        }
        use(datagram[at], datagram.subspan(at + 2, datagram[at + 1] - 2U), at + 2);
        at += datagram[at + 1];
    }
    return true;
}

// RFC 2548 2.4.2: the length, the key and zeros, encrypted with a chain of MD5.
Bytes crypt_key(View text, View salt, View authenticator, View secret, bool encrypt) {
    Bytes out;
    auto pad = md5({secret, authenticator, salt});
    for (std::size_t at = 0; at < text.size(); at += 16) {
        for (std::size_t i = 0; i < 16; ++i) {
            out.push_back(static_cast<std::uint8_t>(text[at + i] ^ pad[i]));
        }
        pad = md5({secret, encrypt ? View(out).subspan(at, 16) : text.subspan(at, 16)});
    }
    return out;
}
void key_attribute(Bytes& out, std::uint8_t type, View key, View authenticator, View secret) {
    Bytes salt = ike::random(2);
    // Two keys of one packet have different salts.
    salt[0] = static_cast<std::uint8_t>(0x80 | (salt[0] & 0x7E) | (type & 1));
    Bytes plain{static_cast<std::uint8_t>(key.size())};
    plain.insert(plain.end(), key.begin(), key.end());
    plain.resize((plain.size() + 15) / 16 * 16);
    const auto cipher = crypt_key(plain, salt, authenticator, secret, true);
    Bytes value;
    ike::put32(value, kMicrosoft);
    value.push_back(type);
    value.push_back(static_cast<std::uint8_t>(2 + salt.size() + cipher.size()));
    value.insert(value.end(), salt.begin(), salt.end());
    value.insert(value.end(), cipher.begin(), cipher.end());
    attribute(out, kVendorSpecific, value);
}

void vendor_attribute(Bytes& out, std::uint8_t type, View value) {
    Bytes whole;
    ike::put32(whole, k3gpp);
    whole.push_back(type);
    whole.push_back(static_cast<std::uint8_t>(value.size() + 2));
    whole.insert(whole.end(), value.begin(), value.end());
    attribute(out, kVendorSpecific, whole);
}
void slice_attribute(Bytes& out, const SliceId& slice) {
    Bytes value{slice.sst};
    if (slice.sd.has_value()) {
        value.insert(value.end(), slice.sd->begin(), slice.sd->end());
    }
    vendor_attribute(out, k3gppSNssai, value);
}
void text_attribute(Bytes& out, std::uint8_t type, const std::string& text) {
    if (!text.empty()) {
        attribute(out, type, view(text));
    }
}
// Calls `use` with each sub-attribute of 3GPP in a Vendor-Specific attribute.
template <typename Use> void each_of_3gpp(View value, Use use) {
    if (value.size() < 4 || ike::get32(value, 0) != k3gpp) {
        return;
    }
    for (std::size_t at = 4; value.size() - at >= 2;) {
        const std::size_t size = value[at + 1];
        if (size < 2 || size > value.size() - at) {
            return;
        }
        use(value[at], value.subspan(at + 2, size - 2));
        at += size;
    }
}
// RFC 2866 3 and RFC 5176 2.3: what stands in the authenticator's place is hashed as zeros.
Bytes keyed_authenticator(View datagram, View secret) {
    Bytes copy(datagram.begin(), datagram.end());
    std::fill_n(copy.begin() + 4, 16, std::uint8_t{0});
    return md5({copy, secret});
}

// Puts the length and the Message-Authenticator in; `authenticator` is the request's.
std::size_t sign(Bytes& out, View secret) {
    out[2] = static_cast<std::uint8_t>((out.size() + 18) >> 8);
    out[3] = static_cast<std::uint8_t>(out.size() + 18);
    attribute(out, kMessageAuthenticator, Bytes(16, 0));
    const auto at = out.size() - 16;
    const auto mac = hmac_md5(secret, out);
    std::ranges::copy(mac, out.begin() + static_cast<std::ptrdiff_t>(at));
    return at;
}

// The Message-Authenticator is right. `authenticator` stands in the packet's own place.
bool verified(View datagram,
              std::size_t at,
              const std::array<std::uint8_t, 16>& authenticator,
              View secret) {
    Bytes copy(datagram.begin(), datagram.end());
    std::ranges::copy(authenticator, copy.begin() + 4);
    std::fill_n(copy.begin() + static_cast<std::ptrdiff_t>(at), 16, std::uint8_t{0});
    return ike::equal(hmac_md5(secret, copy), datagram.subspan(at, 16));
}

} // namespace

std::optional<Request> parse_request(View datagram, View secret) {
    Request out;
    std::size_t mac_at = 0;
    const bool ok = each(datagram, [&](std::uint8_t type, View value, std::size_t at) {
        const std::string text(value.begin(), value.end());
        switch (type) {
            case kUserName:
                out.user_name = text;
                break;
            case kState:
                out.state.assign(value.begin(), value.end());
                break;
            case kCalledStation:
                out.called_station = text;
                break;
            case kCallingStation:
                out.calling_station = text;
                break;
            case kProxyState:
                out.proxy_state.emplace_back(value.begin(), value.end());
                break;
            case kEapMessage:
                out.eap.insert(out.eap.end(), value.begin(), value.end());
                break;
            case kMessageAuthenticator:
                mac_at = value.size() == 16 ? at : 0;
                break;
            default:
                break;
        }
    });
    if (!ok || datagram[0] != kAccessRequest || out.eap.empty() || mac_at == 0) {
        return std::nullopt;
    }
    out.identifier = datagram[1];
    std::copy_n(datagram.begin() + 4, 16, out.authenticator.begin());
    return verified(datagram, mac_at, out.authenticator, secret) ? std::optional(std::move(out))
                                                                 : std::nullopt;
}

Bytes answer(const Request& request, const Answer& answer, View secret) {
    Bytes out{answer.code, request.identifier, 0, 0};
    out.insert(out.end(), request.authenticator.begin(), request.authenticator.end());
    text_attribute(out, kUserName, answer.user_name);
    eap_attributes(out, answer.eap);
    if (!answer.state.empty()) {
        attribute(out, kState, answer.state);
    }
    if (!answer.recv_key.empty()) {
        key_attribute(out, kMppeSendKey, answer.send_key, request.authenticator, secret);
        key_attribute(out, kMppeRecvKey, answer.recv_key, request.authenticator, secret);
    }
    for (const auto& state : request.proxy_state) {
        attribute(out, kProxyState, state);
    }
    sign(out, secret);
    // RFC 2865 3: the Response Authenticator, over the packet with the request's in its place.
    std::ranges::copy(md5({out, secret}), out.begin() + 4);
    return out;
}

Bytes access_request(const AccessRequest& request,
                     View secret,
                     std::array<std::uint8_t, 16>& authenticator) {
    ike::random(authenticator);
    Bytes out{kAccessRequest, request.identifier, 0, 0};
    out.insert(out.end(), authenticator.begin(), authenticator.end());
    text_attribute(out, kUserName, request.user_name);
    text_attribute(out, kCalledStation, request.called_station);
    text_attribute(out, kCallingStation, request.calling_station);
    text_attribute(out, kNasIdentifier, request.nas_identifier);
    if (!request.external_identifier.empty()) {
        vendor_attribute(out, k3gppExternalIdentifier, view(request.external_identifier));
    }
    if (request.slice.has_value()) {
        slice_attribute(out, *request.slice);
    }
    if (!request.state.empty()) {
        attribute(out, kState, request.state);
    }
    eap_attributes(out, request.eap);
    sign(out, secret);
    return out;
}

Bytes access_request(std::uint8_t identifier,
                     View eap,
                     View state,
                     const std::string& calling_station,
                     const std::string& called_station,
                     View secret,
                     std::array<std::uint8_t, 16>& authenticator) {
    AccessRequest request;
    request.identifier = identifier;
    request.eap.assign(eap.begin(), eap.end());
    request.state.assign(state.begin(), state.end());
    request.calling_station = calling_station;
    request.called_station = called_station;
    return access_request(request, secret, authenticator);
}

std::optional<Received>
parse_answer(View datagram, const std::array<std::uint8_t, 16>& authenticator, View secret) {
    Received out;
    std::size_t mac_at = 0;
    const bool ok = each(datagram, [&](std::uint8_t type, View value, std::size_t at) {
        if (type == kEapMessage) {
            out.eap.insert(out.eap.end(), value.begin(), value.end());
        } else if (type == kState) {
            out.state.assign(value.begin(), value.end());
        } else if (type == kMessageAuthenticator && value.size() == 16) {
            mac_at = at;
        } else if (type == kVendorSpecific && value.size() > 24 &&
                   ike::get32(value, 0) == kMicrosoft &&
                   (value[4] == kMppeRecvKey || value[4] == kMppeSendKey) &&
                   (value.size() - 8) % 16 == 0) {
            const auto plain =
                crypt_key(value.subspan(8), value.subspan(6, 2), authenticator, secret, false);
            if (plain[0] < plain.size()) {
                (value[4] == kMppeRecvKey ? out.recv_key : out.send_key)
                    .assign(plain.begin() + 1, plain.begin() + 1 + plain[0]);
            }
        } else if (type == kUserName) {
            out.user_name.assign(value.begin(), value.end());
        }
    });
    if (!ok || mac_at == 0 || !verified(datagram, mac_at, authenticator, secret)) {
        return std::nullopt;
    }
    Bytes copy(datagram.begin(), datagram.end());
    std::ranges::copy(authenticator, copy.begin() + 4);
    if (!ike::equal(md5({copy, secret}), datagram.subspan(4, 16))) {
        return std::nullopt;
    }
    out.code = datagram[0];
    return out;
}

std::optional<DisconnectRequest> parse_disconnect_request(View datagram, View secret) {
    DisconnectRequest out;
    std::size_t mac_at = 0;
    const bool ok = each(datagram, [&](std::uint8_t type, View value, std::size_t at) {
        if (type == kCallingStation) {
            out.calling_station.assign(value.begin(), value.end());
        } else if (type == kEventTimestamp && value.size() == 4) {
            out.event_timestamp = ike::get32(value, 0);
        } else if (type == kProxyState) {
            out.proxy_state.emplace_back(value.begin(), value.end());
        } else if (type == kMessageAuthenticator) {
            mac_at = at;
        } else if (type == kVendorSpecific) {
            each_of_3gpp(value, [&](std::uint8_t sub_type, View text) {
                if (sub_type == k3gppExternalIdentifier) {
                    out.external_identifier.assign(text.begin(), text.end());
                } else if (sub_type == k3gppSNssai && (text.size() == 1 || text.size() == 4)) {
                    SliceId slice{.sst = text[0], .sd = std::nullopt};
                    if (text.size() == 4) {
                        std::ranges::copy(text.subspan(1), slice.sd.emplace().begin());
                    }
                    out.slice = slice;
                }
            });
        }
    });
    if (!ok || datagram[0] != kDisconnectRequest ||
        !ike::equal(keyed_authenticator(datagram, secret), datagram.subspan(4, 16)) ||
        (mac_at != 0 &&
         (datagram.size() - mac_at < 16 || !verified(datagram, mac_at, {}, secret)))) {
        return std::nullopt;
    }
    out.identifier = datagram[1];
    std::copy_n(datagram.begin() + 4, 16, out.authenticator.begin());
    return out;
}

Bytes disconnect_request(const DisconnectRequest& request, View secret) {
    Bytes out{kDisconnectRequest, request.identifier, 0, 0};
    out.resize(kHeader);
    text_attribute(out, kCallingStation, request.calling_station);
    if (!request.external_identifier.empty()) {
        vendor_attribute(out, k3gppExternalIdentifier, view(request.external_identifier));
    }
    if (request.slice.has_value()) {
        slice_attribute(out, *request.slice);
    }
    if (request.event_timestamp.has_value()) {
        Bytes time;
        ike::put32(time, *request.event_timestamp);
        attribute(out, kEventTimestamp, time);
    }
    sign(out, secret);
    std::ranges::copy(keyed_authenticator(out, secret), out.begin() + 4);
    return out;
}

Bytes disconnect_answer(const DisconnectRequest& request,
                        std::optional<std::uint32_t> error_cause,
                        View secret) {
    Bytes out{error_cause ? kDisconnectNak : kDisconnectAck, request.identifier, 0, 0};
    out.insert(out.end(), request.authenticator.begin(), request.authenticator.end());
    if (error_cause.has_value()) {
        Bytes cause;
        ike::put32(cause, *error_cause);
        attribute(out, kErrorCause, cause);
    }
    for (const auto& state : request.proxy_state) {
        attribute(out, kProxyState, state);
    }
    sign(out, secret);
    std::ranges::copy(md5({out, secret}), out.begin() + 4);
    return out;
}

} // namespace non3gpp::radius
