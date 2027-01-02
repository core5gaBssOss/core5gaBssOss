#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "groups.hpp"
#include "places.hpp"
#include "val_services.hpp"

namespace seal {

// SS_LocationHistoryInfoEvent, TS 29.549 V19.9.0 7.1.4 (TS29549_SS_LocationHistoryInfoEvent.yaml):
// the places of a user are kept while an application server wants it.
class PlaceHistory {
public:
    struct Settings {
        std::size_t most = 0; // configurations
        std::chrono::seconds longest{0};
        std::size_t most_places = 0;  // of one configuration; the oldest goes
        std::chrono::seconds kept{0}; // a place, and a configuration after its end
    };
    // Throws when `state` cannot be read.
    PlaceHistory(nf_config::StateMap& state,
                 Settings settings,
                 const PlaceBook& book,
                 const Cells& cells);

    // `content`: LocTracingConfig; as kept afterwards. The ID of the configuration.
    tl::expected<std::string, Refusal>
    create(const ValServices& services, const std::string& caller, nlohmann::json& content);
    tl::expected<nlohmann::json, Refusal> read(const std::string& caller,
                                               const std::string& id) const;
    tl::expected<nlohmann::json, Refusal> replace(const ValServices& services,
                                                  const std::string& caller,
                                                  const std::string& id,
                                                  nlohmann::json content);
    // `patch`: LocTracingConfigPatch.
    tl::expected<nlohmann::json, Refusal> change(const ValServices& services,
                                                 const std::string& caller,
                                                 const std::string& id,
                                                 const nlohmann::json& patch);
    // The places go too.
    tl::expected<void, Refusal> end(const std::string& caller, const std::string& id);

    // array(LocHistoryReport) of `target`, the oldest first. `filter`: ReqLocHistory, or null.
    tl::expected<nlohmann::json, Refusal> reports(const ValServices& services,
                                                  const std::string& caller,
                                                  const nlohmann::json& target,
                                                  const std::string& service,
                                                  const nlohmann::json& filter) const;

    std::set<std::string> wanted(const ValServices& services) const; // GPSIs
    void record(const ValServices& services, Clock::time_point now);
    // The customer does not agree any more.
    void forget(const std::string& gpsi);

private:
    struct Tracing {
        std::string owner;
        nlohmann::json content;
        Clock::time_point until;
        nlohmann::json places = nlohmann::json::array(); // {gpsi, at, location}
        Trigger::Past past;
    };
    std::optional<Refusal> check(const ValServices& services,
                                 const std::string& caller,
                                 nlohmann::json& content,
                                 Clock::time_point& until) const;
    tl::expected<const Tracing*, Refusal> mine(const std::string& caller,
                                               const std::string& id) const;
    tl::expected<nlohmann::json, Refusal> put(const ValServices& services,
                                              const std::string& caller,
                                              const std::string& id,
                                              nlohmann::json content);
    void store(const std::string& id, const Tracing& tracing);

    nf_config::StateMap& state_;
    const Settings settings_;
    const PlaceBook& book_;
    const Cells& cells_;
    mutable std::mutex mutex_;
    std::map<std::string, Tracing> tracings_;
};

} // namespace seal
