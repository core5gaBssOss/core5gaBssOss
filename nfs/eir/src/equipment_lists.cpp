#include "equipment_lists.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace eir {

namespace {

constexpr std::size_t kDeviceDigits = 14; // TAC and serial number, the same in IMEI and IMEISV

bool only_digits(const std::string& text) {
    return std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

} // namespace

tl::expected<EquipmentLists, std::string> EquipmentLists::parse(const nlohmann::json& lists) {
    constexpr std::array<std::pair<const char*, const char*>, 3> kStatus{
        {{"permitted", "WHITELISTED"}, {"prohibited", "BLACKLISTED"}, {"tracked", "GREYLISTED"}}};
    if (!lists.is_object()) {
        return tl::make_unexpected("must be an object");
    }
    EquipmentLists out;
    for (const auto& [name, status] : kStatus) {
        const auto list = lists.find(name);
        if (list == lists.end()) {
            continue;
        }
        if (!list->is_array()) {
            return tl::make_unexpected(std::string(name) + " must be a list");
        }
        for (const auto& entry : *list) {
            const auto digits = entry.is_string() ? entry.get<std::string>() : std::string();
            if (digits.size() < kTypeDigits || digits.size() > kDeviceDigits ||
                !only_digits(digits)) {
                return tl::make_unexpected(std::string(name) + ": " + entry.dump() +
                                           " is not 8 to 14 digits");
            }
            if (!out.status_by_digits_.emplace(digits, status).second) {
                return tl::make_unexpected(digits + " is there twice");
            }
        }
    }
    return out;
}

std::optional<std::string> device_digits(const std::string& pei) {
    const bool imei = pei.starts_with("imei-") && pei.size() == 5 + 15;
    const bool imeisv = pei.starts_with("imeisv-") && pei.size() == 7 + 16;
    if (!imei && !imeisv) {
        return std::nullopt;
    }
    auto digits = pei.substr(pei.find('-') + 1);
    if (!only_digits(digits)) {
        return std::nullopt;
    }
    digits.resize(kDeviceDigits);
    return digits;
}

std::optional<std::string> EquipmentLists::status_of(const std::string& pei) const {
    auto digits = device_digits(pei);
    for (; digits && digits->size() >= kTypeDigits; digits->pop_back()) {
        if (const auto it = status_by_digits_.find(*digits); it != status_by_digits_.end()) {
            return it->second;
        }
    }
    return std::nullopt;
}

} // namespace eir
