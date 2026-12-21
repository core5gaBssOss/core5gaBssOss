#include "ims_sip/identity.hpp"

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

} // namespace ims_sip
