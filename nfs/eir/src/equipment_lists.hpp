#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <unordered_map>

namespace eir {

inline constexpr std::size_t kTypeDigits = 8; // TAC
// The 14 digits of TAC and serial number, the same in IMEI and IMEISV; nullopt: it is neither.
std::optional<std::string> device_digits(const std::string& pei);

// ADR-0894: the operator's `equipment_lists`. An entry is the beginning of an IMEI: 8 digits are a
// type of phone (the TAC, TS 23.003 6.2), 14 digits one phone, anything between a range of serial
// numbers. The longest entry that fits decides, so one phone of a permitted type can be prohibited.
// Not changed after it is made, so it needs no lock.
class EquipmentLists {
public:
    // {"permitted": [...], "prohibited": [...], "tracked": [...]}
    static tl::expected<EquipmentLists, std::string> parse(const nlohmann::json& lists);

    // The EquipmentStatus (TS 29.511) of a PEI; nullopt when no entry fits or it is no IMEI(SV).
    std::optional<std::string> status_of(const std::string& pei) const;

    std::size_t size() const { return status_by_digits_.size(); }

private:
    std::unordered_map<std::string, std::string> status_by_digits_;
};

} // namespace eir
