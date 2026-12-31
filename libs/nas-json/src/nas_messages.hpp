#pragma once

#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace nas_json {

// TS 24.007 11.2.1.1.4; E: a length of two octets.
enum class Format { V, LV, LVE, T, TV, TLV, TLVE };

struct Element {
    std::uint8_t iei; // of half an octet: in the upper half
    std::string_view name;
    std::string_view reference; // the clause of TS 24.501 that defines its value
    Format format;
    std::uint8_t octets; // of V, T and TV, with the IEI
    bool half;           // its value has four bits
};

struct Message {
    std::string_view name;
    std::vector<Element> elements; // after the message type
};

extern const std::map<std::uint8_t, Message> kMessages; // by message type

} // namespace nas_json
