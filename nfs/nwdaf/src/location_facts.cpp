#include "location_facts.hpp"

#include <algorithm>
#include <cctype>

#include "analytics.hpp"

namespace nwdaf {

using nlohmann::json;

tl::expected<LocationFactsSettings, std::string> parse_location_facts(const json& setting) {
    LocationFactsSettings out;
    try {
        out.enabled = setting.at("enabled").get<bool>();
        out.still_after = std::chrono::seconds(setting.at("still_after_seconds").get<int>());
        for (const auto& one : setting.at("things")) {
            LocationFactsSettings::Things things{
                .supi_prefix = one.at("supi_prefix").get<std::string>(),
                .area = one.value("area", std::set<std::string>{})};
            if (!things.supi_prefix.starts_with("imsi-") || things.supi_prefix.size() < 11) {
                return tl::unexpected("a supi_prefix is \"imsi-\" and at least 6 digits");
            }
            for (const auto& tac : things.area) {
                if (tac.size() != 6 || !std::ranges::all_of(tac, [](unsigned char c) {
                        return std::isxdigit(c) != 0;
                    })) {
                    return tl::unexpected("area: a tracking area code has 6 hexadecimal digits");
                }
            }
            out.things.push_back(std::move(things));
        }
    } catch (const json::exception& e) {
        return tl::unexpected(e.what());
    }
    if (out.still_after < std::chrono::seconds(1)) {
        return tl::unexpected("still_after_seconds must be at least 1");
    }
    return out;
}

std::vector<LocationFacts::Fact> LocationFacts::after(const json& notification,
                                                      std::chrono::system_clock::time_point now) {
    std::vector<Fact> out;
    if (!settings_.enabled) {
        return out;
    }
    for (const auto& [supi, stays] : nr_location_stays({notification}, nullptr)) {
        const auto things = std::ranges::find_if(
            settings_.things, [&](const auto& one) { return supi.starts_with(one.supi_prefix); });
        if (things == settings_.things.end()) {
            continue;
        }
        for (const auto& stay : stays) {
            if (cells_.size() >= kMostKnown && !cells_.contains(supi)) {
                cells_.clear(); // then a move of some is seen one cell later
            }
            const auto& cell = stay.where.at("ncgi");
            auto& before = cells_[supi];
            const auto stands = stay.at + settings_.still_after;
            if (!before.is_null() && before != cell && stands > now) {
                out.push_back({supi, "moves", true, stands});
            }
            before = cell;
        }
        if (!things->area.empty() && !stays.empty()) {
            const auto& tai = stays.back().where.at("tai");
            auto tac = tai.is_object() ? tai.value("tac", std::string{}) : std::string{};
            std::ranges::transform(tac, tac.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            const bool inside = std::ranges::any_of(things->area, [&](std::string one) {
                std::ranges::transform(one, one.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                return one == tac;
            });
            out.push_back({supi, "outside", !inside, std::nullopt});
        }
    }
    return out;
}

} // namespace nwdaf
