#pragma once

#include <resip/stack/Uri.hxx>
#include <string>

namespace ims_sip {

// A public identity from a SIP or tel URI, without port, parameters and display name, the host in
// lower case (TS 24.229 5.4.1.2.1). Empty for another scheme.
std::string public_identity(const resip::Uri& uri);

bool valid_sip_uri(const std::string& text);

} // namespace ims_sip
