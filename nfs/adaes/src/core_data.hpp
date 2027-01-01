#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "groups.hpp"
#include "nf_config/state_map.hpp"
#include "ue_tracking/resources.hpp"
#include "usage.hpp"

namespace adaes {

// Gets what the analytics of usage.hpp are made of, as long as a subscription needs it (ADR-1079):
//  - the load of a slice: NS_LOAD_LEVEL of the NWDAF, fetched from the NEF in each period;
//  - the data rates of a phone: a subscription to DN_PERFORMANCE at the NEF. The NWDAF measures a
//    phone only while such a subscription is there. (TS29522_AnalyticsExposure.yaml for both.)
//  - the cells that a phone was in: UE_MOBILITY of the NWDAF, fetched from the NEF in each period
//    (ADR-1080). They are not kept, and only who travels together is told;
//  - the calls of a service API: the log of the CAPIF core function, as an API management function
//    (TS 23.436 8.6.2; TS29222_CAPIF_Auditing_API.yaml).
class CoreData {
public:
    // A GET to the CAPIF core function. Empty function: there is none.
    using Ccf = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        const std::string& path)>;
    struct Settings {
        std::string nef_base; // empty: none, so neither slices nor phones
        std::string af_id;    // of this server at the NEF
        std::vector<Service> services;
        std::chrono::seconds period;
        std::chrono::seconds window; // what the statistics of service APIs are of
        std::chrono::hours history;  // how long the load of a slice is kept
        std::string nrf_base;
        std::string instance_id;
        std::string callback_base;
    };
    // Throws when `kept` cannot be read.
    CoreData(Settings settings,
             ue_tracking::Resources& subscriptions,
             nf_config::StateMap& kept,
             const sbi_core::http2::TlsConfig& tls);

    // The result for a subscription of each kind; nothing: nothing is known yet.
    std::optional<nlohmann::json> slice(const nlohmann::json& subscription) const;
    std::optional<nlohmann::json> application(const nlohmann::json& subscription) const;
    std::optional<nlohmann::json> api(const nlohmann::json& subscription) const;
    std::optional<nlohmann::json> groups(const nlohmann::json& subscription) const;

    // An AnalyticsEventNotification that came to callback_base + "/" + key.
    bool reported(const std::string& key, const nlohmann::json& notification);
    // Once in each period.
    void keep_up(const Ccf& ccf);

private:
    struct Order { // the rates of one phone with one service
        std::string key;
        std::string location; // at the NEF; empty: not ordered yet
        std::optional<Rates> rates;
    };
    static nlohmann::json to_json(const Order& order);
    std::optional<sbi_core::http2::ClientResponse>
    nef(const char* method, const std::string& url, const nlohmann::json& body = nullptr);
    // The AnalyticsData for an AnalyticsRequest. Nothing: there is none.
    std::optional<nlohmann::json> fetch(const nlohmann::json& request);
    void get_slice(const std::string& key, const nlohmann::json& snssai);
    void get_way(const std::string& phone);
    void keep_order(const std::string& name, const std::string& phone, const Service& service);
    void end_order(const std::string& name);
    void get_api(const Ccf& ccf, const std::string& api_name);

    const Settings settings_;
    ue_tracking::Resources& subscriptions_;
    nf_config::StateMap& kept_;
    mutable std::mutex mutex_;
    std::map<std::string, SliceHistory> slices_; // by slice_key()
    std::map<std::string, Order> orders_;        // by service and phone
    std::map<std::string, nlohmann::json> apis_; // by API name: its api_usage()
    std::map<std::string, Way> ways_;            // by phone
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

} // namespace adaes
