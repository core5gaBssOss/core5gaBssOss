#pragma once

#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <resip/stack/Uri.hxx>
#include <string>

namespace ims_sip {

// A public identity from a SIP or tel URI, without port, parameters and display name, the host in
// lower case (TS 24.229 5.4.1.2.1). Empty for another scheme.
std::string public_identity(const resip::Uri& uri);

bool valid_sip_uri(const std::string& text);

// Whom an application server serves with a request on ISC, and the session case: P-Served-User
// (RFC 5502, its sescase), else the asserted identity of an originating request.
struct ServedUser {
    std::string user;
    bool originating = true;
};
std::optional<ServedUser> served_user(const resip::SipMessage& request);

} // namespace ims_sip
