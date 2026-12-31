#pragma once

// ADR-0997: what a V2X application asks of vehicles through this server, and what the vehicles tell
// it: TS 23.286 V19.1.0 9.2 to 9.4, 9.11 to 9.15, 9.19, 9.20; TS 29.486 V19.5.0 5.2, 5.4, 5.5,
// 5.8 to 5.11, 5.13; to the vehicles TS 24.486 V19.0.0 6.2 to 6.6, 6.8.1, 6.8.2, 6.10, 6.12, 6.13,
// 6.16.1.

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
#include <utility>
#include <vector>

#include "app_keys/phone_sender.hpp"
#include "ue_tracking/resources.hpp"
#include "vae_info.hpp"
#include "vehicles.hpp"

namespace vae {

class Services {
public:
    enum class Api { Messages, Groups, Sessions, V2v, Pc5, V2p, Requirements, Control };

    struct Settings {
        std::string server_id;  // of this VAE server, in its messages
        std::string reports_to; // where a vehicle sends its reception reports; the ID follows
        std::set<std::string> services;               // that vehicles may register for; empty: any
        std::map<std::string, std::string> addresses; // V2X service ID: its V2X AS
        std::map<std::string, std::vector<std::string>> groups; // V2X UE IDs, beside the dynamic
        std::map<std::string, Pc5Parameters> pc5;               // by V2X service ID
        unsigned first_layer2_group = 0; // the pool of ProSe Layer-2 Group IDs
        unsigned last_layer2_group = 0;
        std::map<std::string, std::string> qos; // ServiceLevel: a QoS reference of the NEF
        std::string loa_guaranteed;             // LoA, by what the network says of the QoS
        std::string loa_not_guaranteed;
        std::chrono::milliseconds answer{5000}; // for a caller that waits for a vehicle
        std::chrono::seconds report{30};        // for a reception report
        std::chrono::seconds allocation{5};     // for the network to refuse a QoS flow
        std::string self_base;
    };
    struct Peers {
        std::function<void(const std::string& gpsi,
                           std::string document,
                           app_keys::PhoneSender::Done,
                           app_keys::PhoneCaller::Method,
                           std::string path)>
            send;
        std::function<void(const std::string& uri, nlohmann::json body)> notify; // later
        // One whose answer matters: its status and body, nothing when there is none.
        std::function<std::optional<std::pair<int, std::string>>(const std::string& uri,
                                                                 const nlohmann::json& body)>
            ask;
        std::function<std::string(const std::string& ue)> gpsi_of; // empty: not known
        // A QoS session at the NEF: its URI, or nothing. `body` AsSessionWithQoSSubscription.
        std::function<std::optional<std::string>(const nlohmann::json& body)> reserve;
        std::function<void(const std::string& uri)> release;
        std::function<void(std::function<void()>)> later; // what waits for other servers
        // ADR-1004: tells the CHF what prices can depend on. Empty when it is not enabled.
        std::function<void(const std::string& subject, const std::string& fact, nlohmann::json)>
            fact;
    };
    struct Stores {
        ue_tracking::Resources& messages;
        ue_tracking::Resources& deliveries;
        ue_tracking::Resources& groups;
        ue_tracking::Resources& sessions;
        ue_tracking::Resources& v2v;
        ue_tracking::Resources& pc5;
        ue_tracking::Resources& v2p;
        ue_tracking::Resources& requirements;
        ue_tracking::Resources& control;
    };

    Services(Settings settings, Peers peers, Stores stores, Vehicles& vehicles);

    // --- From the V2X applications. What is kept has their data in "data".
    struct Wrong {
        std::string where; // JSON pointer
        std::string why;
        int status = 400;
    };
    ue_tracking::Resources& resources(Api api);
    ue_tracking::Resources& deliveries() { return stores_.deliveries; }
    tl::expected<void, Wrong> check(Api api, const nlohmann::json& data) const;
    std::optional<std::string> create(Api api, const nlohmann::json& data); // nothing: too many
    tl::expected<bool, Wrong>
    replace(Api api, const std::string& id, const nlohmann::json& data); // false: not there
    enum class Removed { Yes, NotThere, NotAgreed };
    Removed remove(Api api, const std::string& id);

    // A message to vehicles, for the subscription `id`; `delivery` DownlinkMessageDeliveryData.
    tl::expected<std::optional<std::string>, Wrong> deliver(const std::string& id,
                                                            const nlohmann::json& delivery);

    // --- From the vehicles. `status` 200 with a message or none, or a refusal.
    struct Answer {
        int status = 200;
        std::optional<Element> message{};
    };
    Answer from_vehicle(const app_keys::PhoneContext& phone, const Element& message);

    // --- From the NEF: UserPlaneNotificationData. False: nobody waits for it.
    bool
    qos_event(const std::string& id, const std::string& ue, const nlohmann::json& notification);

    void tick(); // now and then: what has expired or was not answered

private:
    struct Waiting { // for reception reports, or for QoS flows
        std::set<std::string> left;
        bool failed = false;
        std::string notify; // empty: nobody
        std::chrono::steady_clock::time_point until;
    };
    using Agreed = std::function<void(const std::vector<std::string>& failed)>;

    std::set<std::string> ues_of(const nlohmann::json& target) const;
    bool
    matches(const nlohmann::json& target, const std::string& ue, const std::string& service) const;
    void tell(const std::set<std::string>& ues,
              const std::function<std::vector<Element>(const std::string&)>& messages,
              const Agreed& done,
              app_keys::PhoneCaller::Method method = app_keys::PhoneCaller::Method::Post);
    void start(Api api, const std::string& id, const nlohmann::json& kept, bool update);
    void reserve(const std::string& id, const nlohmann::json& data);
    // ADR-1014: tells the CHF whether a remote driving session of the vehicle stands. With mutex_.
    void tell_steered(const std::string& ue);
    void reported(const std::string& delivery, const std::string& ue, bool well);
    void reserved(const std::string& id, const std::string& ue, bool well);
    void adapt(const std::string& ue, const std::string& service, const std::string& loa);
    std::string uri_of(Api api, const std::string& id) const;
    std::optional<unsigned> free_layer2_group() const;

    Answer registration(const app_keys::PhoneContext& phone, const Element& message);
    Answer uplink(const std::string& gpsi, const std::string& ue, const Element& message);
    Answer group_changed(const std::string& ue, const Element& message);
    Answer discovery(const std::string& ue) const;

    const Settings settings_;
    const Peers peers_;
    Stores stores_;
    Vehicles& vehicles_;
    std::mutex mutex_;                       // of the changes of what is kept, and of the following
    std::map<std::string, Waiting> reports_; // by delivery
    std::map<std::string, Waiting> reservations_; // by application requirement
};

// The part of the settings that is in the configuration of the NF.
tl::expected<Services::Settings, std::string> parse_settings(const nlohmann::json& config);

} // namespace vae
