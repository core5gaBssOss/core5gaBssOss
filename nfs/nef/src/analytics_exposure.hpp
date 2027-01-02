#pragma once

// ADR-0937: analytics for an AF, AnalyticsExposure of TS 29.522 V19.8.0 4.4.14 and 5.6
// (TS29522_AnalyticsExposure.yaml). The NEF asks the NWDAF with Nnwdaf_AnalyticsInfo for a
// fetch and Nnwdaf_EventsSubscription for a subscription (TS 29.520), the UDM for the identities
// of users and groups, and turns the answers into what an AF may see: GPSIs instead of SUPIs,
// and no DNN, S-NSSAI or network area where the operator hides them.
//
// DISCLOSED: one NWDAF, from the configuration. A geographic or civic area of an AF is refused,
// because the NEF has no map from it to tracking areas. Muting (notifFlag) is the NWDAF's.
// Subscriptions are in memory, as all of the NEF's; those of before a restart stay at the NWDAF
// until its next notification, which is answered 404 and ended there.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <expected>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>

#include "stores.hpp"

namespace nef {

struct AnalyticsExposureConfig {
    std::string nwdaf_base; // empty: not offered
    std::string udm_base;
    std::string self_base;
    bool hide_dnn_and_slice = true;
    bool hide_network_area = true; // TS 29.522 table 5.6.3.3.4-1 NOTE 3
    // ADR-1080: NF instance IDs, of the access token, that are told areas although they are hidden.
    std::set<std::string> network_area_consumers;
};

class AnalyticsExposure {
public:
    using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& method, const std::string& url, const std::string& body)>;
    using Notify = std::function<void(
        const std::string& af_id, const std::string& url, const nlohmann::json& notification)>;

    AnalyticsExposure(AnalyticsExposureConfig config,
                      AfDocumentStore& store,
                      Send send,
                      Notify notify);

    sbi_core::http2::Response fetch(const std::string& consumer, const nlohmann::json& request);
    sbi_core::http2::Response
    create(const std::string& af_id, const std::string& consumer, const nlohmann::json& asked);
    sbi_core::http2::Response
    replace(const std::string& af_id, const std::string& id, const nlohmann::json& asked);
    sbi_core::http2::Response remove(const std::string& af_id, const std::string& id);
    // array(NnwdafEventsSubscriptionNotification) of the NWDAF.
    sbi_core::http2::Response
    notified(const std::string& af_id, const std::string& id, const nlohmann::json& notification);

private:
    template <typename T> using Or = std::expected<T, sbi_core::http2::Response>;
    Or<nlohmann::json> target(const nlohmann::json& tgt_ue, const std::string& where);
    Or<nlohmann::json>
    at_nwdaf(const std::string& af_id, const std::string& id, const nlohmann::json& asked);
    std::optional<std::string> gpsi_of(const std::string& supi);
    // SUPIs and internal groups out, GPSIs in; the operator's own names out where they are hidden.
    nlohmann::json for_af(nlohmann::json value, bool hide_area);
    static nlohmann::json area_for_af(const nlohmann::json& network_area, bool hide_area);
    // The analytics of an answer or a notification under the names of TS 29.522.
    nlohmann::json results(const nlohmann::json& from, bool fetched, bool hide_area);
    nlohmann::json event_for_af(const nlohmann::json& notification);
    nlohmann::json as_resource(nlohmann::json asked, const nlohmann::json& answer);
    std::mutex& lock_of(const std::string& id);

    AnalyticsExposureConfig config_;
    AfDocumentStore& store_;
    Send send_;
    Notify notify_;
    std::array<std::mutex, 64> locks_; // the changes of one subscription in order; before mutex_
    std::mutex mutex_;                 // never held across a call
    std::map<std::string, std::string> at_nwdaf_; // subscriptionId: its resource at the NWDAF
};

} // namespace nef
