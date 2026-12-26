#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The UE radio capability ID (ADR-0909): TS 23.003 V19.8.0 29.2 says which hexadecimal digits it
// has, TS 24.501 V19.8.0 9.11.3.68 how they are packed: the first digit in bits 4 to 1 of an octet.
namespace tbcd_core::radio_capability_id {

inline constexpr std::uint8_t kIei = 0x67;
// Type, 2 digits Version ID, 11 digits RCI; type, 8 digits Vendor ID, 11 digits RCI.
inline constexpr std::size_t kNetworkDigits = 14, kManufacturerDigits = 20;

// Upper-case digits, when they are an ID of one of the two types.
inline std::optional<std::string> valid(std::string digits) {
    const bool network = digits.size() == kNetworkDigits && digits[0] == '1';
    const bool manufacturer = digits.size() == kManufacturerDigits && digits[0] == '0';
    if ((!network && !manufacturer) || !std::all_of(digits.begin(), digits.end(), [](char c) {
            return std::isxdigit(static_cast<unsigned char>(c)) != 0;
        })) {
        return std::nullopt;
    }
    std::transform(digits.begin(), digits.end(), digits.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return digits;
}
inline bool by_network(const std::string& digits) {
    return !digits.empty() && digits[0] == '1';
}

// The contents of the element, octets 3 to n. `digits` is valid.
inline std::vector<std::uint8_t> pack(const std::string& digits) {
    const auto value = [](char c) {
        return static_cast<std::uint8_t>(c <= '9' ? c - '0' : c - 'A' + 10);
    };
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < digits.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(value(digits[i + 1]) << 4 | value(digits[i])));
    }
    return out;
}
inline std::optional<std::string> unpack(const std::vector<std::uint8_t>& contents) {
    constexpr const char* kDigits = "0123456789ABCDEF";
    std::string out;
    for (const auto octet : contents) {
        out.push_back(kDigits[octet & 0x0F]);
        out.push_back(kDigits[octet >> 4]);
    }
    return valid(std::move(out));
}

// The whole element from octet 1 on, as the SBI has it (TS 29.571, PlmnAssiUeRadioCapId).
inline std::vector<std::uint8_t> element(const std::string& digits) {
    auto contents = pack(digits);
    std::vector<std::uint8_t> out{kIei, static_cast<std::uint8_t>(contents.size())};
    out.insert(out.end(), contents.begin(), contents.end());
    return out;
}
inline std::optional<std::string> from_element(const std::vector<std::uint8_t>& ie) {
    if (ie.size() < 2 || ie[0] != kIei || ie.size() != std::size_t{ie[1]} + 2) {
        return std::nullopt;
    }
    return unpack({ie.begin() + 2, ie.end()});
}

} // namespace tbcd_core::radio_capability_id
