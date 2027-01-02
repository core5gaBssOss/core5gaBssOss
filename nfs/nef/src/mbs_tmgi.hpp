#pragma once

// ADR-1094: group identities (TMGI) for an application function, MBSTMGI of TS 29.522 V19.8.0
// 4.4.29.2 and 5.19 (TS29522_MBSTMGI.yaml). The NEF has an MB-SMF give them out (Nmbsmf_TMGI,
// TS 29.532), which it finds at the NRF, and knows which application function has which.
//
// DISCLOSED: that is kept in memory, as everything of this NEF: after a restart an application
// function asks for new ones, and the old ones end by themselves. A service area is tracking areas
// and cells; a geographical one is refused, as this NEF has no map. No Websocket, no test event.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/store_quota.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

namespace nef {

// The apiRoot of an MB-SMF of `search_result` (SearchResult of TS 29.510) that serves all of
// `area` (MbsServiceArea; null: anywhere); else the cause for the application function.
tl::expected<std::string, std::string> mbsmf_for(const nlohmann::json& search_result,
                                                 const nlohmann::json& area);

class MbsTmgis {
public:
    using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& method, const std::string& url, const std::string& body)>;
    // One ExpiryNotif for `af_id` at `url`.
    using Notify = std::function<void(
        const std::string& af_id, const std::string& url, const nlohmann::json& notification)>;

    MbsTmgis(std::string nrf_base, sbi_core::StoreLimits limits, Send send, Notify notify);

    sbi_core::http2::Response allocate(const nlohmann::json& request);   // TmgiAllocRequest
    sbi_core::http2::Response deallocate(const nlohmann::json& request); // TmgiDeallocRequest
    // The apiRoot of the MB-SMF that gave `tmgi` to `af_id`.
    std::optional<std::string> mbsmf_of(const std::string& af_id, const nlohmann::json& tmgi) const;
    // One that came with a session of `af_id`.
    void adopt(const std::string& af_id,
               const std::string& mbsmf,
               const nlohmann::json& tmgi,
               std::time_t until);
    // Tells of those whose time is over, and forgets them.
    void sweep(std::chrono::system_clock::time_point now);

    // An MB-SMF for all of `area` (MbsServiceArea or null), or what the application function gets.
    tl::expected<std::string, sbi_core::http2::Response> find(const nlohmann::json& area) const;

private:
    struct One {
        nlohmann::json tmgi;
        std::string af_id, mbsmf, notification_uri;
        std::time_t until = 0;
    };
    // The keys of `tmgis` by MB-SMF; nothing when one is not of `af_id`.
    std::optional<std::map<std::string, std::set<std::string>>>
    of(const std::string& af_id, const nlohmann::json& tmgis) const;
    nlohmann::json tmgis_of(const std::set<std::string>& keys) const;
    sbi_core::http2::Response fresh(const nlohmann::json& request);
    sbi_core::http2::Response refreshed(const nlohmann::json& request);

    const std::string nrf_base_;
    const sbi_core::StoreLimits limits_;
    const Send send_;
    const Notify notify_;
    std::mutex order_;         // one request after the other, so that the limits hold
    mutable std::mutex mutex_; // of `given_`
    std::map<std::string, One> given_;
};

} // namespace nef
