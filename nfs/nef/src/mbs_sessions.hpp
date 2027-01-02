#pragma once

// ADR-1095: multicast and broadcast sessions of an application function, MBSSession of TS 29.522
// V19.8.0 4.4.29.3, 4.4.29.4 and 5.20 (TS29522_MBSSession.yaml). The NEF has the MB-SMF make them
// (Nmbsmf_MBSSession, TS 29.532), and passes on its news.
//
// DISCLOSED: kept in memory, as everything of this NEF: after a restart an application function
// cannot change or end its sessions any more, and the MB-SMF ends them with their group identity.
// By configuration this NEF does not ask the PCF itself (TS 23.247 7.1.1.3, step 10): the MB-SMF
// does. An area is tracking areas and cells; a geographical one is refused, as this NEF has no map.

#include "sbi_core/http2_server.hpp"
#include "sbi_core/store_quota.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "mbs_tmgi.hpp"

namespace nef {

class MbsSessions {
public:
    using Response = sbi_core::http2::Response;
    // `self_base`: the own address, for the news of the MB-SMF and for the links in answers.
    MbsSessions(std::string self_base,
                sbi_core::StoreLimits limits,
                MbsTmgis& tmgis,
                MbsTmgis::Send send,
                MbsTmgis::Notify notify);

    // `caller`: who has the token. What one made, others do not see. `path`: of the resource.
    Response
    create(const std::string& caller, const std::string& path, const nlohmann::json& request);
    Response
    update(const std::string& caller, const std::string& ref, const nlohmann::json& changes);
    Response remove(const std::string& caller, const std::string& ref);

    Response subscribe(const std::string& caller,
                       const std::string& path,
                       const nlohmann::json& request); // MbsSessionSubsc
    Response subscriptions(const std::string& caller) const;
    Response subscription(const std::string& caller, const std::string& id) const;
    Response unsubscribe(const std::string& caller, const std::string& id);
    // Forgets what is over: sessions without their group identity, and subscriptions.
    void sweep(std::chrono::system_clock::time_point now);
    Response notified(const std::string& id, const nlohmann::json& news); // StatusNotifyReqData

private:
    struct Session {
        std::string caller, af_id, url; // `url`: at the MB-SMF
        nlohmann::json id;              // MbsSessionId
        nlohmann::json tmgi;            // null: the application function does not know it
        nlohmann::json area_id, area;   // AreaSessionId, MbsServiceArea
        bool smaller_area = false;      // it understands ReducedMbsServArea
    };
    struct Subscription {
        std::string caller, url;
        nlohmann::json content; // MbsSessionSubsc
    };
    std::optional<Session> session(const std::string& caller, const std::string& ref) const;
    // Makes one at the MB-SMF `root`.
    tl::expected<nlohmann::json, Response> subscribed(const std::string& caller,
                                                      const std::string& path,
                                                      const std::string& root,
                                                      const nlohmann::json& request);

    const std::string self_base_;
    const sbi_core::StoreLimits limits_;
    MbsTmgis& tmgis_;
    const MbsTmgis::Send send_;
    const MbsTmgis::Notify notify_;
    mutable std::mutex mutex_;
    std::map<std::string, Session> sessions_;
    std::map<std::string, Subscription> subscriptions_;
};

} // namespace nef
