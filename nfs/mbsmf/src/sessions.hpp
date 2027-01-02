#pragma once

// Multicast and broadcast sessions, TS 23.247 V19.3.0 7.1.1.2 to 7.1.1.7 and TS 29.532 V19.3.0
// 5.3.2.2 to 5.3.2.8 (ADR-1095).

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "nf_config/state_map.hpp"
#include "tmgis.hpp"
#include "ue_tracking/mailbox.hpp"
#include "ue_tracking/resources.hpp"

namespace mbsmf {

// Who decides the quality: a PCF, or this MB-SMF by its own settings.
struct Policies {
    struct Made {
        std::string ref;         // for the two below
        nlohmann::json decision; // MbsPolicyDecision of TS 29.537; null: none
    };
    std::function<tl::expected<Made, Refusal>(const nlohmann::json& context)> // MbsPolicyCtxtData
        create;
    // `change`: MbsPolicyCtxtDataUpdate. The answer is the new decision.
    std::function<tl::expected<nlohmann::json, Refusal>(const std::string& ref,
                                                        const nlohmann::json& change)>
        update;
    std::function<void(const std::string& ref)> remove;
};

class Sessions {
public:
    struct FrequencyArea { // MBS FSA ID of TS 23.003, and a tracking area that is in it
        std::string id;
        nlohmann::json tai;
    };
    struct Settings {
        std::size_t most = 0;
        nlohmann::json areas; // array(Tai) that this MB-SMF serves; empty: all
        std::vector<FrequencyArea> frequency_areas;
    };
    struct Created {
        std::string ref;
        nlohmann::json session; // ExtMbsSession, as its maker gets it
    };

    // Throws when `kept` cannot be read.
    Sessions(nf_config::StateMap& kept,
             Settings settings,
             Tmgis& tmgis,
             Policies policies,
             ue_tracking::Mailbox& news);

    // `wanted`: ExtMbsSession.
    tl::expected<Created, Refusal>
    create(const std::string& consumer, nlohmann::json wanted, Time now);
    // `changes`: array(PatchItem). The answer is the session if its area had to be made smaller.
    tl::expected<std::optional<nlohmann::json>, Refusal>
    update(const std::string& ref, const nlohmann::json& changes, Time now);
    std::optional<Refusal> release(const std::string& ref, Time now);

    // `wanted`: MbsSessionSubscription. The answer is the one that is made, with its ID.
    struct Subscribed {
        std::string id;
        nlohmann::json subscription;
    };
    tl::expected<Subscribed, Refusal>
    subscribe(const std::string& consumer, const nlohmann::json& wanted, Time now);
    tl::expected<nlohmann::json, Refusal> change_subscription(const std::string& consumer,
                                                              const std::string& id,
                                                              const nlohmann::json& changes,
                                                              Time now);

    // Whether base stations send the broadcast `ref`, TS 23.247 7.3.5: who wants to know is told
    // when it is new.
    void delivery(const std::string& ref, bool started, Time now);
    // The data of `ref` has to go to another tunnel from now on: {"address", "port"}.
    void ingress(const std::string& ref, const nlohmann::json& tunnel, Time now);
    std::map<std::string, nlohmann::json> all() const { return sessions_.all(); }

    // Ends the sessions whose time is over or whose group identity is.
    void sweep(Time now);
    // Ends it by the operator's own wish (ADR-1097); its subscribers hear that it is off the air.
    void stop(const std::string& ref, Time now);
    std::size_t count() const;

private:
    struct Area {
        nlohmann::json served;
        bool smaller = false;
    };
    tl::expected<Area, Refusal> served_part(const nlohmann::json& area) const;
    // Whether another session may not be beside one of `tmgi` and `area`; `except` is not looked
    // at.
    std::optional<Refusal> in_the_way(const nlohmann::json& session,
                                      const nlohmann::json& tmgi,
                                      const std::string& except) const;
    nlohmann::json frequency_ids(const nlohmann::json& area) const;
    void end(const std::string& ref, const nlohmann::json& kept, Time now); // without news

    const Settings settings_;
    Tmgis& tmgis_;
    const Policies policies_;
    ue_tracking::Mailbox& news_;
    std::mutex changing_; // one change of a session after the other
    ue_tracking::Resources sessions_;
};

// StatusNotifyReqData from what Sessions gave to the mailbox.
nlohmann::json status_notification(const nlohmann::json& news);

} // namespace mbsmf
