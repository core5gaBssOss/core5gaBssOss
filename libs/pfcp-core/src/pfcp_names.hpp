#pragma once

#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace pfcp_core::names {

struct Element {
    std::string_view name;
    bool grouped = false;
};

extern const std::map<std::uint8_t, std::string_view> kMessages; // without "PFCP "
extern const std::map<std::uint16_t, Element> kElements;
// The elements of each message and each grouped element, by name.
extern const std::map<std::string_view, std::vector<std::string_view>> kContents;

} // namespace pfcp_core::names
