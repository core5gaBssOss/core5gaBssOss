#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "contexts.hpp"
#include "registrations.hpp"
#include "ue_tracking/resources.hpp"

namespace ees {

// The common server of a group of phones where no ECS keeps it: the EES that settles it tells the
// other EESs. Common EAS announcement, TS 23.558 V19.10.0 8.19, TS 29.558 V19.8.0 5.14
// (TS29558_Eees_CommonEASAnnouncement.yaml).
class GroupServers {
public:
    struct Settings {
        std::string nrf_base;
        std::string instance_id;
        std::string self_base;
        std::string ees_id;
        std::chrono::seconds lifetime; // the API has no end of a common server
    };
    GroupServers(Settings settings,
                 std::vector<Peer> peers,
                 ue_tracking::Resources& kept,
                 const sbi_core::http2::TlsConfig& tls);

    // {group, easId, endPt, eesId, until} and, of another EES that says it, eesEndPt. Nothing: the
    // group has no common server of this application.
    std::optional<nlohmann::json> find(const std::string& group, const std::string& eas_id) const;
    // Makes `server` the common one of the group, unless it has one, and announces it. The
    // CommonEASBinding that holds.
    tl::expected<nlohmann::json, std::string> settle(const std::string& group,
                                                     const Registrations::Registration& server);
    enum class Taken { Yes, Ours, Full };
    // What another EES announces (CommonEASInfo). When two EESs have settled one at the same time,
    // that of the smaller EES ID holds at both. Ours: that is this EES, or one before.
    Taken take(const nlohmann::json& info);
    // Ends what is over, and announces again what a peer did not take.
    void refresh(const Registrations& servers);
    void stop() { worker_.stop(); }

private:
    std::optional<std::pair<std::string, nlohmann::json>> entry(const std::string& group,
                                                                const std::string& eas_id) const;
    void announce(const std::string& id);

    const Settings settings_;
    const std::vector<Peer> peers_;
    ue_tracking::Resources& kept_;
    mutable std::mutex mutex_;
    sbi_core::http2::Client client_; // for the worker only
    sbi_core::OAuth2Client token_;
    sbi_core::BoundedWorker worker_{1000}; // last: its thread uses the others
};

} // namespace ees
