#pragma once

#include <optional>
#include <resip/stack/Token.hxx>
#include <string>

// P-Charging-Vector (RFC 7315 5.6), which every CSCF reads and completes for charging (TS 24.229
// 7.2A.5). Its first element is "icid-value=...", with no token before it, and reSIProcate reads
// the header as a token with parameters: the whole first element becomes the token's value, and
// asking it for the icid-value parameter finds nothing. The other parameters (p_origIoi,
// p_termIoi, p_icidGeneratedAt) work as usual.

namespace ims_sip {

// The ICID without quotes, wherever the parameter stands. nullopt if absent or empty.
std::optional<std::string> icid_value(const resip::Token& charging_vector);

// nullopt if icid is empty or holds a character that would need escaping.
std::optional<resip::Token> make_charging_vector(const std::string& icid,
                                                 const std::string& generated_at,
                                                 const std::string& orig_ioi);

} // namespace ims_sip
