#pragma once

#include <nlohmann/json_fwd.hpp>

#include <optional>
#include <string>

extern "C" {
#include <NGAP-PDU.h>
}

// Any parameter of an NGAP message by its name in TS 38.413 (ADR-1046), for a price:
//
//   {"RRCEstablishmentCause": "mo-Data",
//    "UserLocationInformation": {"userLocationInformationNR": {"tAI": {"tAC": "000001", ...}}}}
//
// An information element is named by its ID without "id-", a member by its ASN.1 identifier, a
// CHOICE has the member that is chosen. A PLMN identity is "<mcc>-<mnc>", an S-NSSAI is that of TS
// 29.571, any other octet or bit string is hexadecimal. Extensions are not in it.
namespace ngap {

std::string message_name(const NGAP_PDU_t& pdu); // empty: not one of those that can be read
nlohmann::json message_json(const NGAP_PDU_t& pdu);

// Why there is no such parameter, or nothing. Only the message and the element are looked at.
std::optional<std::string> unknown_parameter(const std::string& message,
                                             const std::string& json_pointer);

// What a rule can name, for the console (ADR-1051): {"messages": {name: type}, "types": {type:
// {member: type, or null for a value}}}. The first entry of a list is the member "0".
nlohmann::json parameters();

} // namespace ngap
