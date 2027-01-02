#pragma once

// ADR-1101: planned broadcasts of companies outside, MBSUserService and MBSUserDataIngestSession of
// TS 29.522 V19.8.0 4.4.29.5, 4.4.29.6, 5.26 and 5.27 (TS29522_MBSUserService.yaml,
// TS29522_MBSUserDataIngestSession.yaml). An MBSF does them (TS 29.580). The NEF looks after what
// belongs to whom, who pays, and passes on the news.

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <mutex>
#include <optional>
#include <string>

#include "mbs_tmgi.hpp"
#include "nf_config/state_map.hpp"
#include "ue_tracking/resources.hpp"

namespace nef {

class MbsBroadcasts {
public:
    using Response = sbi_core::http2::Response;
    enum class Kind { Service, Session, Subscription };
    struct Settings {
        std::string self_base; // the own address, for the news of the MBSF
        std::string nrf_base;
        std::size_t most = 0;
        std::size_t most_of_one = 0; // caller, and kind
    };
    // The application function that `caller` is, or may be: nothing for `wanted` that it may not.
    // `wanted` empty: who pays when the request does not say it.
    using Payer = std::function<std::optional<std::string>(const std::string& caller,
                                                           const std::string& wanted)>;

    // Throws when `kept` cannot be read.
    MbsBroadcasts(nf_config::StateMap& kept,
                  Settings settings,
                  MbsTmgis::Send send,
                  MbsTmgis::Notify notify,
                  Payer payer);

    // `caller`: who has the token. What one made, others do not see. `path`: of the collection.
    Response
    create(Kind kind, const std::string& caller, const std::string& path, nlohmann::json body);
    Response list(Kind kind, const std::string& caller);
    // GET, PUT, PATCH (merge patch) and DELETE of one.
    Response one(Kind kind,
                 const std::string& method,
                 const std::string& caller,
                 const std::string& id,
                 nlohmann::json body = nullptr);
    // MBSUserDataIngStatNotif, to the address with `hook`.
    Response notified(const std::string& hook, const nlohmann::json& news);

private:
    struct Found {
        std::string key; // of kept_
        nlohmann::json record;
    };
    // By the ID that the MBSF gave.
    std::optional<Found> find(Kind kind, const std::string& caller, const std::string& id) const;
    std::size_t count(Kind kind, const std::string& caller) const;
    // Names who pays in each part of a session. `before`: the session, for a merge patch.
    std::optional<Response> name_payer(const std::string& caller,
                                       nlohmann::json& session,
                                       const nlohmann::json& before) const;
    std::optional<std::string> mbsf() const;

    const Settings settings_;
    const MbsTmgis::Send send_;
    const MbsTmgis::Notify notify_;
    const Payer payer_;
    // {"kind", "caller", "id", "url" at the MBSF}; of a subscription also "hook" and "notifUri".
    ue_tracking::Resources kept_;
};

} // namespace nef
