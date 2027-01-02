#pragma once

#include <nlohmann/json.hpp>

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
#include "val_services.hpp"

namespace seal {

// SS_Events, TS 29.549 V19.9.0 7.5.1 (TS29549_SS_Events.yaml): an application server hears of new,
// changed and ended groups, of changed profiles, and of the places of its users.
class Events {
public:
    // What the events of places need; without it they are not offered.
    struct Places {
        const PlaceBook& book;
        const ServiceAreas& areas;
        const Cells& cells;
    };
    struct Subscription {
        std::string id;
        nlohmann::json content; // SEALEventSubscription, with the time of its end
    };

    // Throws when `state` cannot be read.
    Events(nf_config::StateMap& state,
           Mailbox::Settings settings,
           const Groups& groups,
           std::optional<Places> places,
           Mailbox::Deliver deliver);

    tl::expected<Subscription, Refusal>
    subscribe(const ValServices& services, const std::string& caller, nlohmann::json content);
    tl::expected<nlohmann::json, Refusal> replace(const ValServices& services,
                                                  const std::string& caller,
                                                  const std::string& id,
                                                  nlohmann::json content);
    // `patch`: SEALEventSubscriptionPatch.
    tl::expected<nlohmann::json, Refusal> change(const ValServices& services,
                                                 const std::string& caller,
                                                 const std::string& id,
                                                 const nlohmann::json& patch);
    tl::expected<void, Refusal> end(const std::string& caller, const std::string& id);

    // `before` and `after`: VALGroupDocument, null for a new or an ended group.
    void
    group(const ValServices& services, const nlohmann::json& before, const nlohmann::json& after);
    void profiles(const ValServices& before, const ValServices& after);

    // The phone with this GPSI is at another place.
    void moved(const ValServices& services, const std::string& gpsi, const Place& place);
    // Compares the places with the areas that are watched. Called again and again, on one thread.
    void watch(const ValServices& services, Clock::time_point now);
    // The GPSIs whose places the subscriptions need.
    std::set<std::string> wanted(const ValServices& services);

private:
    struct Checked {
        Mailbox::Subscription subscription;
        nlohmann::json reports; // array(SEALEventDetail) for an answer at once
        bool at_once = false;
    };
    // One event of a subscription as it is checked.
    struct Asked {
        const ValServices& services;
        const std::string& caller;
        const std::set<std::string>& mine; // the services of the caller
        nlohmann::json& event;             // EventSubscription; what is not known is taken out
        nlohmann::json& report;            // SEALEventDetail of now
        nlohmann::json missing = nlohmann::json::array();
        const char* missing_kind = ""; // the attribute of PartialEventSubscFailRep
        bool any = true;               // something is known
    };
    // What is wrong with it.
    std::optional<Refusal> check_groups(Asked& asked) const;
    std::optional<Refusal> check_users(Asked& asked, bool places) const;
    std::optional<Refusal> check_deviation(Asked& asked) const;
    std::optional<Refusal> check_area(Asked& asked) const;

    tl::expected<Checked, Refusal>
    checked(const ValServices& services, const std::string& caller, nlohmann::json content) const;
    tl::expected<nlohmann::json, Refusal> put(const ValServices& services,
                                              const std::string& caller,
                                              const std::string& id,
                                              nlohmann::json content);
    // `detail`: SEALEventDetail for a subscriber with this EventSubscription; null: nothing.
    void tell(const std::function<nlohmann::json(const Mailbox::Reader& reader,
                                                 const nlohmann::json& event)>& detail);

    // array(LocationArea5G) around a user, or of a name, or as given. Null: not known now.
    nlohmann::json around(const ValServices& services,
                          const std::set<std::string>& of,
                          const nlohmann::json& reference) const;
    nlohmann::json deviations(const ValServices& services,
                              const Mailbox::Reader& reader,
                              const nlohmann::json& event,
                              Clock::time_point now);
    nlohmann::json in_and_out(const ValServices& services,
                              const Mailbox::Reader& reader,
                              const nlohmann::json& event);

    const Groups& groups_;
    const std::optional<Places> places_;

    // What was told last, by subscription and by what it watches. Gone with a restart: then the
    // present state is told again.
    struct Told {
        std::string what;
        Clock::time_point at;
    };
    std::map<std::string, Told> deviations_, next_deviations_;
    std::map<std::string, std::set<nlohmann::json>> present_, next_present_; // ValTargetUe

    Mailbox mailbox_; // last: its thread
};

} // namespace seal
