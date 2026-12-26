#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <tl/expected.hpp>
#include <vector>

namespace cbcf {

// The text of a warning as phones read it: TS 23.041 V19.4.0 9.4.2.2.5 (up to 15 pages of 82
// octets) with the alphabets and the CBS data coding scheme of TS 23.038 V19.0.0 5 and 6.2.
struct Pages {
    std::uint8_t coding = 0; // the data coding scheme
    std::vector<std::uint8_t> contents;
};

// The GSM 7 bit alphabet when it has all characters of `text` (UTF-8), else UCS2. `language` is of
// ISO 639, two letters, or empty. The error says why the text cannot be sent.
tl::expected<Pages, std::string> pages_of(std::string_view text, const std::string& language);

} // namespace cbcf
