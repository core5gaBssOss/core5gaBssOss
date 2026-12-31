#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "ue_tracking/resources.hpp"

namespace ees {

// A connection of a phone with the quality that an application server orders: Eees_SessionWithQoS,
// TS 29.558 V19.8.0 5.6 (TS29558_Eees_SessionWithQoS.yaml). The core gives it by the NEF's
// AsSessionWithQoS (TS 29.122 5.14).

// What a SessionWithQoS asks for that cannot be done. Nothing: it can.
std::optional<std::string> qos_error(const nlohmann::json& session);
// The first attribute that an update may not change and changes.
std::optional<std::string> qos_fixed(const nlohmann::json& before, const nlohmann::json& wanted);
// The AsSessionWithQoSSubscription for it.
nlohmann::json qos_for_core(const nlohmann::json& session, const std::string& callback);

class QosSessions {
public:
    struct Settings {
        std::string nef_base; // empty: there is no such service
        std::string nrf_base;
        std::string instance_id;
        std::string callback_base; // its last part is the ID of the session
    };
    struct Refusal {
        int status = 500; // 403: the core does not give it, 503: it does not answer
        std::string cause;
    };

    QosSessions(Settings settings,
                ue_tracking::Resources& kept,
                const sbi_core::http2::TlsConfig& tls);

    // `session` of `owner`, ordered at the core; its ID.
    tl::expected<std::string, Refusal> add(const std::string& owner, const nlohmann::json& session);
    // Nothing: it is done.
    std::optional<Refusal> change(const std::string& id, const nlohmann::json& session);
    // False: there is none. The core hears of it in the background.
    bool end(const std::string& id);
    // A UserPlaneNotificationData of the NEF. False: there is no such session.
    bool notified(const std::string& id, const nlohmann::json& notification);
    void stop() { worker_.stop(); }

private:
    tl::expected<sbi_core::http2::ClientResponse, Refusal>
    ask(const std::string& method, const std::string& url, const std::string& body);

    const Settings settings_;
    ue_tracking::Resources& kept_; // {owner, content, core: the URI at the NEF}
    sbi_core::http2::Client core_;
    sbi_core::http2::Client servers_;
    sbi_core::OAuth2Client token_;
    sbi_core::BoundedWorker worker_{1000}; // last: its thread uses the others
};

} // namespace ees
