#pragma once

// ADR-0996: what a drone system (USS) configures in its drones through this server, and what the
// drones report back: C2 operation modes, change of USS, detect and avoid (DAA), flight path
// monitoring and no-transmit zones (NTZ). TS 23.255 V19.5.0 7.4, 7.6, 7.7, 7.9, 7.11; TS 29.257
// V19.5.0 5.2, 5.4, 5.5, 5.7, 5.9; to the drones TS 24.257 V19.4.0 6.2 to 6.12.

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

#include "app_keys/phone_sender.hpp"
#include "drones.hpp"
#include "uae_info.hpp"
#include "ue_tracking/positions.hpp"
#include "ue_tracking/resources.hpp"

namespace uae {

class Management {
public:
    enum class Api { C2, Uss, Daa, FlightPath, Ntz };

    struct Settings {
        std::string server_id; // UaeServerId, a URI
        // The drone and the controller of a UAS by its group ID.
        std::map<std::string, std::vector<std::string>> groups;
        double direct_range = 1000; // metres between both for direct C2
        bool follow_drones = false; // all that are registered, for zones and messages between them
        std::chrono::milliseconds answer{5000}; // for a caller that waits for drones
    };
    struct Peers {
        std::function<void(
            const std::string& gpsi, std::string document, app_keys::PhoneSender::Done)>
            send;
        // A notification, later.
        std::function<void(const std::string& uri, nlohmann::json body)> notify;
        // One whose answer matters: its status and body, nothing when there is none.
        std::function<std::optional<std::pair<int, std::string>>(const std::string& uri,
                                                                 const nlohmann::json& body)>
            ask;
        std::function<std::map<std::string, ue_tracking::UeState>()> places;
        std::function<std::string(const nlohmann::json& uav_id)> gpsi_of; // empty: not known
        // ADR-1004: tells the CHF what prices can depend on. Empty when it is not enabled.
        std::function<void(const std::string& subject, const std::string& fact, nlohmann::json)>
            fact;
    };
    struct Stores {
        ue_tracking::Resources& c2;
        ue_tracking::Resources& uss;
        ue_tracking::Resources& daa;
        ue_tracking::Resources& paths;
        ue_tracking::Resources& zones;
        ue_tracking::Resources& hosts; // drones that want to hear of others around them
    };

    Management(Settings settings,
               Peers peers,
               Stores stores,
               const Drones& drones,
               ue_tracking::Cells cells);

    // --- From the drone systems. A refusal is the JSON pointer and what is wrong there.
    struct Wrong {
        std::string where;
        std::string why;
    };
    // The GPSIs of a UasId.
    tl::expected<std::vector<std::string>, Wrong> members(const nlohmann::json& uas_id,
                                                          const std::string& where) const;
    // What is kept of a policy of one of the four APIs with resources.
    tl::expected<nlohmann::json, Wrong> check(Api api, const nlohmann::json& policy) const;
    // Puts it into the drones and tells the consumer when that is done.
    std::optional<std::string>
    create(Api api, nlohmann::json kept, const std::string& owner); // its ID; nothing: too many
    bool replace(Api api, const std::string& id, nlohmann::json kept);
    bool remove(Api api, const std::string& id);
    ue_tracking::Resources& resources(Api api);

    // TS 23.255 7.4.2.1. False: the drones have a C2 configuration of another system, or there are
    // too many.
    bool initiate_c2(const nlohmann::json& configure_data, std::vector<std::string> gpsis);

    enum class Told { Yes, NoPolicy, NotReached };
    // 7.6.2.3: all drones of the UAS have changed. 7.7.2.2.2: all have been told of all events.
    Told change_uss(const nlohmann::json& request,
                    const std::vector<std::string>& gpsis,
                    const std::string& owner);
    Told inform_daa(const nlohmann::json& events,
                    const std::vector<std::string>& gpsis,
                    const std::string& owner);

    // --- From the drones. `status` 200 with a message or none, or a refusal.
    struct Answer {
        int status = 200;
        std::optional<Element> message{};
    };
    Answer from_drone(const std::string& gpsi, const Element& message);
    void registered(const std::string& gpsi); // it gets what is configured for it
    void gone(const std::string& gpsi);

    // --- From the network.
    void moved(const std::string& gpsi);
    std::set<std::string> wanted() const; // whose places it needs

private:
    struct Batch;
    using Policies = std::vector<std::pair<std::string, nlohmann::json>>;

    Policies of_drone(Api api, const std::string& gpsi) const;
    bool owns(Api api, const std::vector<std::string>& gpsis, const std::string& owner) const;
    Element message_for(Api api, const std::string& gpsi, const nlohmann::json* kept) const;
    void configure(Api api, const std::string& id, const nlohmann::json& kept);
    void completed(Api api, const nlohmann::json& kept, bool successful);
    void configure_zones_everywhere();
    // To each drone, one after the other; true when each agreed to each in time.
    bool tell_all(const std::vector<std::string>& gpsis,
                  const std::function<std::vector<Element>(const std::string&)>& messages);
    std::vector<nlohmann::json> zones() const;
    nlohmann::json place_of(const std::string& gpsi) const;

    Answer selected_c2(const std::string& gpsi, const Element& message);
    Answer switch_c2(const std::string& gpsi);
    Answer switched_c2(const std::string& gpsi, const Element& message);
    void tell_mode(const std::string& gpsi, const nlohmann::json& mode) const;
    Answer daa_event(const std::string& gpsi, const Element& message);
    Answer path_report(const std::string& gpsi, const Element& message);
    Answer uss_changed(const std::string& gpsi, const Element& message);
    Answer zone_notice(const std::string& gpsi, const Element& message);
    Answer to_nearby(const std::string& gpsi, const Element& message);
    Answer host(const std::string& gpsi, const Element& message);
    void tell_zone(const std::string& gpsi, bool inside, const nlohmann::json& bands);
    void leaves_uss(const std::string& gpsi, const nlohmann::json& place);
    void enforce(const std::string& gpsi, const nlohmann::json& place);
    void tell_host(const std::string& gpsi);

    const Settings settings_;
    const Peers peers_;
    Stores stores_;
    const Drones& drones_;
    const ue_tracking::Cells cells_;
    std::mutex mutex_; // of the changes of what is kept, and of the following
    std::map<std::string, std::set<std::string>> inside_; // GPSI: the zones it is in
    std::map<std::string, std::string> suggested_;        // policy and GPSI: the USS
    std::map<std::string, nlohmann::json> near_;          // what a host was told last
};

} // namespace uae
