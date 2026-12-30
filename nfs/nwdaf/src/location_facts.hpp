#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

// ADR-1012: of things that the operator lists, as rental cars and trackers, the CHF is told whether
// they move and whether they are outside their area, so that a price can depend on it. Never where
// they are, and nothing of anybody who is not listed. From the AMF's location reports, so a thing
// "moves" when it changes its cell.
namespace nwdaf {

struct LocationFactsSettings {
    struct Things {
        std::string supi_prefix;
        std::set<std::string> area; // tracking area codes; empty: it has none
    };
    bool enabled = false;
    std::chrono::seconds still_after{300}; // without another cell it stands
    std::vector<Things> things;
};
tl::expected<LocationFactsSettings, std::string>
parse_location_facts(const nlohmann::json& setting);

class LocationFacts {
public:
    explicit LocationFacts(LocationFactsSettings settings) : settings_(std::move(settings)) {}

    struct Fact {
        std::string supi;
        std::string name;
        nlohmann::json value;
        std::optional<std::chrono::system_clock::time_point> until;
    };
    // What the CHF has to hear after an AmfEventNotification. One thread at a time.
    std::vector<Fact> after(const nlohmann::json& notification,
                            std::chrono::system_clock::time_point now);

private:
    static constexpr std::size_t kMostKnown = 1'000'000;
    const LocationFactsSettings settings_;
    std::map<std::string, nlohmann::json> cells_; // by SUPI, the last one
};

} // namespace nwdaf
