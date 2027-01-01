#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "registrations.hpp"

namespace ees {

// The data network of this EES has too many applications, and a share of them has to move:
// Eecs_ACREvents, TS 29.558 V19.8.0 6.7 (TS29558_Eecs_ACREvents.yaml), TS 23.558 V19.10.0
// 8.8.3.11.

struct OverloadSettings {
    bool enabled = false;
    std::string dnn; // the data network of this EES
};
tl::expected<OverloadSettings, std::string> parse_overload(const nlohmann::json& setting);

// An application of a phone that moves away.
struct Mover {
    std::string client_id;
    std::string ac_id;
    std::string server_id; // the registration of its server
};
// Which applications move, `ratio` percent of all that are used here, rounded up. Only those can
// that an EES may move by itself: the phone's client, this EES and the server have the way
// SOURCE_EES_EXECUTED (ACRScenario) in common. Which of them it is, the standard leaves open: they
// are taken in the order of their client IDs, which are random.
std::vector<Mover> choose_movers(const std::map<std::string, nlohmann::json>& clients,
                                 const std::vector<Registrations::Registration>& servers,
                                 const nlohmann::json& ees_profile,
                                 int ratio,
                                 Registrations::Clock::time_point now);

// Asks the ECS to tell of an overload, and keeps that subscription, on its own thread.
class OverloadWatch {
public:
    struct Settings {
        std::string ecs_base;
        std::string nrf_base;
        std::string instance_id;
        std::string ees_id;
        std::string dnn;
        std::string callback; // the whole URI, nobody else knows it
        std::chrono::seconds lifetime;
    };
    OverloadWatch(Settings settings, const sbi_core::http2::TlsConfig& tls);

private:
    void run(const std::stop_token& stop);
    bool ask();
    std::optional<sbi_core::http2::ClientResponse>
    call(const char* method, const std::string& url, const std::string& body);

    const Settings settings_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
    std::string subscription_; // its URI; empty: none
    std::jthread thread_;      // last: it uses all of the above
};

} // namespace ees
