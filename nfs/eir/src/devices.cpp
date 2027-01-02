#include "devices.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "equipment_lists.hpp"

namespace eir {

Devices::Devices(const std::vector<nlohmann::json>& rows) {
    for (const auto& row : rows) {
        Row one{.status = row.at("status").get<std::string>(), .valid_until = std::nullopt};
        if (const auto until = row.value("valid_until", nlohmann::json()); until.is_string()) {
            one.valid_until = sbi_core::parse_rfc3339(until.get<std::string>());
            if (!one.valid_until) {
                throw std::runtime_error("valid_until is no time: " + until.dump());
            }
        }
        rows_.emplace(row.at("digits").get<std::string>() + "/" + row.value("subscriber", ""),
                      std::move(one));
    }
}

std::optional<std::string>
Devices::status_of(const std::string& pei, const std::string& supi, Clock::time_point now) const {
    auto digits = device_digits(pei);
    if (!digits) {
        return std::nullopt;
    }
    for (; digits->size() >= kTypeDigits; digits->pop_back()) {
        for (const auto& subscriber : {supi, std::string()}) {
            const auto it = rows_.find(*digits + "/" + subscriber);
            if (it != rows_.end() && (!it->second.valid_until || now < *it->second.valid_until)) {
                return it->second.status;
            }
        }
    }
    return std::nullopt;
}

} // namespace eir
