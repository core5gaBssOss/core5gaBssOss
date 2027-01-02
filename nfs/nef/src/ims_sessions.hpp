#pragma once

// ADR-1105: 3gpp-ims-sm, TS 29.522 V19.8.0 4.4.46 and 5.42 (TS29522_ImsSessionManagement.yaml),
// TS 23.228 V19.8.0 AG.2: an application of a company in a call, or a call of it alone. The NEF
// asks the HSS which IMS AS serves the user, gives the request to that one, and the news back to
// the company.
//
// The ID of a session is the one of its IMS AS, which a company also gets with IMS events
// (ADR-0920): so PUT may name a call that the NEF has not seen before, AG.2.1.1 step 1.
//
// DISCLOSED: the first change of such a call is a PUT; a PATCH needs a session that the NEF knows.
// A company sees only the channels that it asked for itself.

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "mbs_broadcasts.hpp"
#include "nf_config/state_map.hpp"
#include "ue_tracking/resources.hpp"

namespace nef {

class ImsSessions {
public:
    using Response = sbi_core::http2::Response;
    struct Settings {
        std::string self_base;
        std::string nrf_base;
        std::string hss_base;
        std::size_t most = 0;
        std::size_t most_of_one = 0;
    };
    // One ImsSessionEventNotification. `is_result`: the application came into the call, which is
    // what a company may be charged for.
    using Notify = std::function<void(const std::string& af_id,
                                      const std::string& url,
                                      const nlohmann::json& news,
                                      bool is_result)>;
    // Throws when `kept` cannot be read.
    ImsSessions(nf_config::StateMap& kept,
                Settings settings,
                MbsTmgis::Send send,
                Notify notify,
                MbsBroadcasts::Payer payer);

    // `caller`: who has the token. What one made, others do not see. Bodies are ImsSession.
    Response create(const std::string& caller, const nlohmann::json& wanted);
    Response list(const std::string& caller) const;
    Response get(const std::string& caller, const std::string& session) const;
    Response
    replace(const std::string& caller, const std::string& session, const nlohmann::json& wanted);
    Response
    patch(const std::string& caller, const std::string& session, const nlohmann::json& changes);
    Response remove(const std::string& caller, const std::string& session);
    // ImsSessionEventNotification of an IMS AS, at the callback of one record.
    Response notified(const std::string& key, const nlohmann::json& news);

private:
    struct Mine {
        std::string key;
        nlohmann::json record; // {"caller", "session", "root", "data": ImsSession, "adds"}
    };
    std::optional<Mine> mine(const std::string& caller, const std::string& session) const;
    // The API roots of the IMS ASs of the users of this session, those that get a channel first.
    std::vector<std::string> servers_of(const nlohmann::json& info) const;
    nlohmann::json for_ims_as(const nlohmann::json& info, const std::string& key) const;
    std::optional<Response> refusal(const std::string& caller, nlohmann::json& wanted) const;

    const Settings settings_;
    const MbsTmgis::Send send_;
    const Notify notify_;
    const MbsBroadcasts::Payer payer_;
    ue_tracking::Resources kept_;
    std::mutex& lock_of(const std::string& key);
    std::array<std::mutex, 64> locks_; // one record: the news of a change come after its answer
};

} // namespace nef
