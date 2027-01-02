#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "groups.hpp"
#include "ue_tracking/positions.hpp"
#include "ue_tracking/report_rules.hpp"
#include "val_services.hpp"

namespace seal {

using ue_tracking::Cells;
using ue_tracking::Clock;

// The last place of a phone.
struct Place {
    nlohmann::json location;                // LocationInfo, TS29122_MonitoringEvent.yaml
    std::optional<Clock::time_point> since; // nothing: from before the start of the server
};

// The places that are known, by GPSI.
class PlaceBook {
public:
    // True: it is another place than before. An empty location: it is not known any more.
    bool set(const std::string& gpsi, nlohmann::json location, std::optional<Clock::time_point> at);
    std::optional<Place> of(const std::string& gpsi) const;

private:
    mutable std::mutex mutex_;
    std::map<std::string, Place> places_;
};

// The GPSI of `target` (ValTargetUe) in the first of the services `of` that knows it.
std::optional<std::string>
gpsi_of(const ValServices& services, const std::set<std::string>& of, const nlohmann::json& target);

// Why it cannot be told whether a phone is in a LocationArea5G or a GeographicArea. Nothing: it
// can.
std::optional<std::string> unusable_area(const nlohmann::json& area);
std::optional<std::string> unusable_shape(const nlohmann::json& shape);
// array(LocationArea5G) with this GeographicArea only.
nlohmann::json area_of(nlohmann::json shape);
// Whether a place is in one of `areas`, array(LocationArea5G). Nothing: it cannot be told.
std::optional<bool>
inside(const nlohmann::json& areas, const nlohmann::json& location, const Cells& cells);
// From a place to the nearest shape of `areas`, 0 inside. Nothing: it cannot be told.
std::optional<double>
metres_to(const nlohmann::json& areas, const nlohmann::json& location, const Cells& cells);

// When a place is reported: TriggeringCriteria, TS 29.549 7.1.1.4.2.4.
class Trigger {
public:
    // `criteria`: null for each new place. `in_area`: there are areas to compare with. `gap`: the
    // shortest time between two reports.
    static tl::expected<Trigger, Refusal>
    parse(const nlohmann::json& criteria, bool in_area, std::chrono::seconds gap);

    struct Past {
        std::optional<std::string> last;       // what is compared, of the last place
        std::optional<Clock::time_point> sent; // the last report
        bool due = false;                      // also: report the first place
    };
    // Whether `location` is to be reported now. `is_inside`: the areas; nothing: not known.
    bool due(Past& past,
             const nlohmann::json& location,
             std::optional<bool> is_inside,
             const Cells& cells,
             Clock::time_point now) const;
    static void done(Past& past, Clock::time_point now);

private:
    std::optional<std::string> compared(const nlohmann::json& location,
                                        std::optional<bool> is_inside,
                                        const Cells& cells) const;

    std::optional<std::chrono::seconds> period_; // nothing: when the place is another one
    std::string condition_;                      // LocChangeCond; empty: any other place
    std::optional<bool> side_;                   // only inside, or only outside
    std::chrono::seconds gap_{0};
};

} // namespace seal
