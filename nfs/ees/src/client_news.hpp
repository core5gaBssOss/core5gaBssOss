#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "places.hpp"
#include "ue_tracking/resources.hpp"

namespace ees {

// Tells an application server which phones have an application that fits it:
// Eees_AppClientInformation, TS 29.558 V19.8.0 5.5 (TS29558_Eees_AppClientInformation.yaml), TS
// 23.558 8.6.4.

// What an ACInfoSubscription asks for that cannot be done. Nothing: it can.
std::optional<std::string> client_news_error(const nlohmann::json& subscription);
// The application clients (ACProfile) of an EECRegistration that the subscription asks for and
// that the server of this EASProfile serves: nobody learns what else a phone runs.
nlohmann::json clients_for(const nlohmann::json& subscription,
                           const nlohmann::json& server,
                           const nlohmann::json& registration);

// A subscription is kept as a PlaceWatch.
class ClientNews {
public:
    // The EASProfile of the subscriber's server. Nothing: it may not be told now.
    using Server = std::function<std::optional<nlohmann::json>(const PlaceWatch& watch)>;
    using Told = std::function<void(const PlaceWatch& watch, const std::string& gpsi)>;

    // The two functions run on the thread of this object, until stop().
    ClientNews(ue_tracking::Resources& kept,
               Server server,
               Told told,
               const sbi_core::http2::TlsConfig& tls);

    // A phone's client has registered (`before` is null) or changed its registration.
    void came(const nlohmann::json& registration, const nlohmann::json& before);
    // Tells this subscriber of those who are here already.
    void tell_all(const std::string& id, const std::vector<nlohmann::json>& registrations);
    void expire();
    void stop() { worker_.stop(); }

private:
    void deliver(const std::string& id, const nlohmann::json& clients, const std::string& gpsi);

    ue_tracking::Resources& kept_;
    const Server server_;
    const Told told_;
    sbi_core::http2::Client servers_;
    sbi_core::BoundedWorker worker_{10000}; // last: its thread uses the others
};

} // namespace ees
