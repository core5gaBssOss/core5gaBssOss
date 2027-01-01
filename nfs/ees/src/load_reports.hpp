#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "registrations.hpp"
#include "ue_tracking/resources.hpp"

namespace ees {

// This EES as a data producer of an ADAES (TS 23.436 V19.5.0 8.8.2.1, steps 4 to 9): it tells how
// many phones and applications use it. By SS_ADCCF_DataCollection, TS 29.549 V19.9.0 7.10.13
// (TS29549_SS_ADCCF_DataCollection.yaml), the only API of the standard for such data. Its data
// event IDs and the text in DataOutput are not in the standard; here the event is EDGE_PLATFORM
// and the text is JSON with the names of EdgePlatformAnalytics (TS 29.549 7.10.7.4.2.8):
// {"eesConn": phones, "eas": {EAS ID: {"easConn": applications, "available": bool}}}.

// Why a DataCollectionSub cannot be used. Nothing: it can.
std::optional<std::string> load_subscription_error(const nlohmann::json& subscription);

// That text. `clients`: as they are kept (to_json(Client)).
std::string load_of(const std::vector<Registrations::Registration>& servers,
                    const std::map<std::string, nlohmann::json>& clients,
                    Registrations::Clock::time_point now);

// Sends each subscription {"owner", "content", "expires"} its reports, on its own thread.
class LoadReports {
public:
    LoadReports(ue_tracking::Resources& subscriptions,
                const sbi_core::http2::TlsConfig& tls,
                std::function<std::string()> load);

private:
    void run(const std::stop_token& stop);

    ue_tracking::Resources& subscriptions_;
    const std::function<std::string()> load_;
    std::map<std::string, std::chrono::steady_clock::time_point> next_;
    sbi_core::http2::Client client_;
    std::jthread thread_; // last: it uses all of the above
};

} // namespace ees
