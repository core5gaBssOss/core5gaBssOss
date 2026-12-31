#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "tpdu.hpp"

// ADR-1011: the text of an SMS of the operator, in the GSM 7 bit default alphabet of TS 23.038
// 6.2.1, packed as in 6.1.2.1.1. Only the characters that ASCII has as well, without its
// extension table.
namespace smsc {

struct Text {
    std::uint8_t septets = 0; // TP-UDL
    Bytes user_data;
};
// Nothing: a character that is not there, no text, or more than 160.
std::optional<Text> encode_text(const std::string& text);

// Of a phone, in the 7 bit alphabet or UCS2; a character that ASCII does not have is a '?'.
// Nothing: another coding, or a part of a longer message (it has a header).
std::optional<std::string> read_text(const Submit& submit);

} // namespace smsc
