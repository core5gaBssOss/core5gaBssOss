#pragma once

// ADR-1112: the operator's table of devices (the business table eir.equipment, edited on the
// console), as the EIR looks things up in it.

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace eir {

class Devices {
public:
    using Clock = std::chrono::system_clock;

    Devices() = default;
    explicit Devices(const std::vector<nlohmann::json>& rows);

    // The status of the row with the most digits; of two with the same digits, the one for this
    // subscriber. A row that is no longer valid does not count.
    std::optional<std::string> status_of(const std::string& pei,
                                         const std::string& supi,
                                         Clock::time_point now = Clock::now()) const;
    std::size_t size() const { return rows_.size(); }

private:
    struct Row {
        std::string status;
        std::optional<Clock::time_point> valid_until;
    };
    std::unordered_map<std::string, Row> rows_; // digits, '/' and the subscriber
};

} // namespace eir
