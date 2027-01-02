#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "groups.hpp"
#include "places.hpp"
#include "service_areas.hpp"
#include "ue_tracking/mailbox.hpp"
#include "ue_tracking/resources.hpp"
#include "val_services.hpp"

namespace seal {

// SS_LocationReporting, TS 29.549 V19.9.0 7.1.1 (TS29549_SS_LocationReporting.yaml): an application
// server says when it wants to hear where a user is.
class PlaceReports {
public:
    // Throws when `state` cannot be read.
    PlaceReports(nf_config::StateMap& state,
                 Mailbox::Settings settings,
                 const PlaceBook& book,
                 const ServiceAreas& areas,
                 const Cells& cells,
                 Mailbox::Deliver deliver);

    struct Configuration {
        std::string id;
        nlohmann::json content; // LocationReportConfiguration
    };
    tl::expected<Configuration, Refusal>
    create(const ValServices& services, const std::string& caller, nlohmann::json content);
    tl::expected<nlohmann::json, Refusal> read(const std::string& caller,
                                               const std::string& id) const;
    tl::expected<nlohmann::json, Refusal> replace(const ValServices& services,
                                                  const std::string& caller,
                                                  const std::string& id,
                                                  nlohmann::json content);
    // `patch`: LocationReportConfigurationPatch.
    tl::expected<nlohmann::json, Refusal> change(const ValServices& services,
                                                 const std::string& caller,
                                                 const std::string& id,
                                                 const nlohmann::json& patch);
    tl::expected<void, Refusal> end(const std::string& caller, const std::string& id);

    std::set<std::string> wanted(const ValServices& services) const; // GPSIs
    // Sends what is due. Called again and again, on one thread.
    void send(const ValServices& services, Clock::time_point now);

private:
    struct Progress {
        nlohmann::json content; // that it belongs to
        Trigger::Past past;
        std::optional<Clock::time_point> not_before; // after a report that was not taken
    };
    // `content` as it is kept; a report for an answer at once goes into `report`.
    std::optional<Refusal> check(const ValServices& services,
                                 const std::string& caller,
                                 nlohmann::json& content,
                                 nlohmann::json& report) const;
    nlohmann::json areas_of(const std::string& owner, const nlohmann::json& content) const;
    tl::expected<nlohmann::json, Refusal> put(const ValServices& services,
                                              const std::string& caller,
                                              const std::string& id,
                                              nlohmann::json content);

    const Mailbox::Settings settings_;
    const PlaceBook& book_;
    const ServiceAreas& areas_;
    const Cells& cells_;
    const Mailbox::Deliver deliver_;
    ue_tracking::Resources configurations_;
    std::map<std::string, Progress> progress_; // of the sending thread
};

} // namespace seal
