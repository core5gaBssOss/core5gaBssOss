#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "nf_config/state_map.hpp"
#include "partners.hpp"
#include "provisioning.hpp"
#include "ue_tracking/resources.hpp"
#include "ue_tracking/tracker.hpp"

namespace ecs {

// What the server keeps of a resource: who made it, until when, and its content.
struct Kept {
    std::string owner; // the NF instance ID in the access token
    std::optional<Clock::time_point> expires;
    nlohmann::json content;                        // EESProfile or ECSServProvSubscription
    nlohmann::json told = nlohmann::json::array(); // what the phone knows, without the times
    // UserLocation, where the phone was at its last request: until the NEF follows it.
    nlohmann::json place = nlohmann::json::object();
    bool over(Clock::time_point now) const { return expires.has_value() && *expires <= now; }
};
nlohmann::json to_json(const Kept& kept);
Kept kept_of(const nlohmann::json& stored);

struct Settings {
    std::vector<Edn> edns;
    std::chrono::seconds valid{0}; // of an answer
    std::string nef_base;          // empty: the place of a phone is not asked for
    std::string nrf_base;
    std::string instance_id;
    std::string callback_base;
    std::vector<Partner> partners;
};

// Answers for phones, and the notifications of those that want to hear of changes
// (TS 24.558 7.2.2.4): of the servers, and of the place of the phone.
class Provisioning {
public:
    // Throws when `phones` cannot be read.
    Provisioning(Settings settings,
                 ue_tracking::Resources& servers,
                 ue_tracking::Resources& subscriptions,
                 ue_tracking::Resources& of_partners, // their subscriptions
                 nf_config::StateMap& phones,
                 const sbi_core::http2::TlsConfig& tls);

    // The EDNConfigInfo; empty: no server serves it. Asks the NEF where the phone is when nothing
    // else says it, and the partners when no server here serves it.
    nlohmann::json answer(Wanted wanted, const std::string& gpsi);
    // Of a new or changed subscription; remembers its place.
    nlohmann::json answer(Kept& subscription);

    // For a partner: of the servers here that it may see, never of other partners.
    nlohmann::json answer(const Partner& partner, const nlohmann::json& request) const;
    const std::vector<Partner>& partners() const { return partners_.all(); }

    bool reported(const std::string& gpsi, const nlohmann::json& notification) {
        return tracker_.notified(gpsi, notification);
    }
    // Something changed: whoever has to be told is, soon.
    void changed();
    // The phones that have subscriptions are followed, others not any more.
    void follow_soon();
    // Forgets what was not renewed.
    void expire();
    // Before what it uses ends.
    void stop();

private:
    std::vector<Server> servers() const;
    // The UserLocation of a phone; empty: nobody says it.
    nlohmann::json locate(const std::string& gpsi);
    void tell();
    void tell_partners();
    bool send(const std::string& uri, const nlohmann::json& body);

    const Settings settings_;
    ue_tracking::Resources& servers_;
    ue_tracking::Resources& subscriptions_;
    ue_tracking::Resources& of_partners_;
    Partners partners_;
    sbi_core::http2::Client nef_client_;
    sbi_core::http2::Client asking_;
    sbi_core::http2::Client phones_client_;
    sbi_core::OAuth2Client nef_token_;
    ue_tracking::Tracker tracker_;
    std::atomic<bool> telling_ = false;
    // Last: their threads end before what they use does.
    sbi_core::BoundedWorker notices_{100};
    sbi_core::BoundedWorker follows_{100};
};

} // namespace ecs
