#include "ims_sip/identity.hpp"

#include <resip/stack/ExtensionHeader.hxx>
#include <rutil/BaseException.hxx>

namespace ims_sip {
namespace {

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

} // namespace

std::string public_identity(const resip::Uri& uri) {
    const std::string scheme = text(uri.scheme());
    if (scheme == "tel") {
        return "tel:" + text(uri.user());
    }
    if (scheme != "sip" && scheme != "sips") {
        return "";
    }
    resip::Data host = uri.host();
    host.lowercase();
    // The HSS knows identities as SIP URIs; "sips" only asks for TLS on the way.
    return "sip:" + (uri.user().empty() ? "" : text(uri.user()) + "@") + text(host);
}

bool valid_sip_uri(const std::string& text) {
    try {
        const resip::Uri uri{resip::Data(text)};
        return uri.scheme() == "sip" && !uri.host().empty();
    } catch (const resip::BaseException&) {
        return false;
    }
}

std::optional<ServedUser> served_user(const resip::SipMessage& request) {
    static const resip::ExtensionHeader kServedUser("P-Served-User");
    if (request.exists(kServedUser) && !request.header(kServedUser).empty()) {
        const auto& raw = request.header(kServedUser).front().value();
        const std::string value(raw.data(), raw.size());
        const auto open = value.find('<');
        const auto close = value.find('>');
        if (open == std::string::npos || close == std::string::npos || close < open) {
            return std::nullopt;
        }
        const resip::Uri uri(resip::Data(value.substr(open + 1, close - open - 1)));
        return ServedUser{.user = public_identity(uri),
                          .originating = value.find("sescase=term", close) == std::string::npos};
    }
    if (request.exists(resip::h_PAssertedIdentities) &&
        !request.header(resip::h_PAssertedIdentities).empty()) {
        return ServedUser{
            .user = public_identity(request.header(resip::h_PAssertedIdentities).front().uri()),
            .originating = true};
    }
    return std::nullopt;
}

} // namespace ims_sip
