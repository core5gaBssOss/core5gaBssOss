#pragma once

#include <cstdint>
#include <map>
#include <string_view>

namespace pfcp_core::names {

struct Element {
    std::string_view name;
    bool grouped = false;
};

extern const std::map<std::uint8_t, std::string_view> kMessages; // without "PFCP "
extern const std::map<std::uint16_t, Element> kElements;

} // namespace pfcp_core::names
