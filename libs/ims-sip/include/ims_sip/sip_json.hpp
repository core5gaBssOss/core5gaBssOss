#pragma once

#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>

// Any parameter of a SIP message by its name (ADR-1047), for a price:
//
//   {"method": "INVITE", "requestUri": "sip:...",
//    "P-Access-Network-Info": {"value": "3GPP-NR-FDD", "utran-cell-id-3gpp": "..."},
//    "sdp": {"audio": {"port": 5000, "codec": "AMR-WB", "bandwidth": 49}}}
//
// A header has its value and its parameters, whose names are in lower case; one without a value of
// its own is `true`. Of a header with several values, and of several media of one kind, the first
// counts. `status` is that of a response. `bandwidth` is the b=AS of SDP in kbit/s.
//
// Digests and what protects the way to the phone (Authorization, Security-Client, ...) are never in
// it.
namespace ims_sip {

std::string message_name(const resip::SipMessage& message); // "INVITE" or "INVITE-response"
nlohmann::json message_json(const resip::SipMessage& message);

// Why there is no such message or parameter, or nothing. Of the pointer, the first name is looked
// at, and for SDP the first three.
std::optional<std::string> unknown_parameter(const std::string& message,
                                             const std::string& json_pointer);

// What a rule can name, for the console (ADR-1051): {"messages": {name: type}, "types": {type:
// {member: type, or null for a value}}}. The parameters of a header field
// beside its value are not in it.
nlohmann::json parameters();

} // namespace ims_sip
