#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Any parameter of a 5GS NAS message by its name in TS 24.501 V19.8.0 (ADR-1050), for a price.
//
// A message is named as in the title of its table, with a hyphen for what is no letter or digit:
// REGISTRATION-REQUEST, PDU-SESSION-ESTABLISHMENT-ACCEPT. DEREGISTRATION-REQUEST and
// DEREGISTRATION-ACCEPT end with -UE-ORIGINATING or -UE-TERMINATED. Its elements are named as in
// the table: "5GMM-cause", "PDU-session-type".
//
// A value of one octet or less is a number, as coded. A DNN is text; an S-NSSAI {"sst", "sd"}, of
// an NSSAI the first; a tracking area {"mcc", "mnc", "tac"}; the Session-AMBR {"uplink",
// "downlink"} in kbit/s. Everything else is hexadecimal. The 5GSM messages also have
// "PDU-session-ID" and "PTI". What protects or carries the customer's secrets and contents is not
// here (unknown_parameter() refuses it).
namespace nas_json {

struct Content {
    std::string name;
    nlohmann::json elements;
};

// The messages in a plain NAS message: itself, a 5GSM message in its payload, and a message in a
// NAS message container that is not ciphered. Empty for what is none; never throws.
std::vector<Content> messages(const std::vector<std::uint8_t>& plain);

// Whether it has a NAS message container whose content cannot be read, thus is ciphered.
bool has_ciphered_part(const std::vector<std::uint8_t>& plain);

// Why there is no such message or parameter, or nothing.
std::optional<std::string> unknown_parameter(const std::string& message,
                                             const std::string& json_pointer);

// What a rule can name, for the console (ADR-1051): {"messages": {name: type}, "types": {type:
// {member: type, or null for a value}}}. The first entry of a list is the member "0".
nlohmann::json parameters();

} // namespace nas_json
