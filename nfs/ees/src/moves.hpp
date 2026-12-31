#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <string>

#include "ue_tracking/resources.hpp"

namespace ees {

// An application moves to another server while it is used (Application Context Relocation, ACR):
// TS 23.558 V19.10.0 8.8. Who is told of it: the phone's client by Eees_ACREvents (TS 24.558
// V19.5.0 5.4, TS24558_Eees_ACREvents.yaml), the servers by Eees_ACRManagementEvent (TS 29.558
// V19.8.0 5.8, TS29558_Eees_ACRManagementEvent.yaml).

// Why a subscription cannot be used. Nothing: it can.
std::optional<std::string> phone_events_error(const nlohmann::json& subscription);
std::optional<std::string> server_events_error(const nlohmann::json& subscription);
// FailureAcrMgntEventInfo for each event of an AcrMgntEventsSubscription that is never told.
nlohmann::json events_not_told(const nlohmann::json& subscription);

// What is told. A phone's: `ue_id`, `eas_id` and `ac_id` (may be empty) of the application.
struct PhoneNews {
    std::string ue_id;
    std::string eas_id;
    std::string ac_id;
    const char* event;      // ACREventIDs
    nlohmann::json content; // the other members of ACRInfoNotification
};
// Whether a kept subscription is about it.
bool wants(const nlohmann::json& stored, const PhoneNews& news);

// What is kept of a subscription.
struct Listener {
    std::string owner; // the NF instance ID in the access token
    std::string ue_id; // a phone's; empty: a server's
    std::optional<std::chrono::system_clock::time_point> expires;
    nlohmann::json content;
    // A phone's: what became of its context, told with the end of the move (ACRInfoNotification).
    nlohmann::json context = nlohmann::json::object();
};
nlohmann::json to_json(const Listener& listener);
Listener listener_of(const nlohmann::json& stored);

class Moves {
public:
    Moves(ue_tracking::Resources& phones,
          ue_tracking::Resources& servers,
          const sbi_core::http2::TlsConfig& tls);

    // On their own thread; a notification that is not taken is lost, there is no later one.
    void tell_phone(PhoneNews news);
    // `report`: an AcrMgntEventReport. For the subscriptions of `owner` for this server.
    void
    tell_server(const std::string& owner, const std::string& eas_id, const nlohmann::json& report);
    // `answer`: the EECContextPushRes of the next EES; nothing: the context did not move.
    void context_moved(const std::string& ue_id, const std::optional<nlohmann::json>& answer);
    // Other work for the same thread, in order with the notifications.
    void later(std::function<void()> work);
    void expire();
    void stop() { worker_.stop(); }

private:
    void send(const std::string& uri, const nlohmann::json& body);

    ue_tracking::Resources& phones_;
    ue_tracking::Resources& servers_;
    sbi_core::http2::Client client_;
    sbi_core::BoundedWorker worker_{1000}; // last: its thread uses the others
};

} // namespace ees
