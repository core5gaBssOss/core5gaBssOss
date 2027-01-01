#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "nf_config/state_map.hpp"
#include "reporting.hpp"

namespace adaes {

// Edge load analytics, TS 23.436 V19.5.0 8.8, SS_ADAE_EdgeLoadAnalytics, TS 29.549 V19.9.0 7.10.7
// (TS29549_SS_ADAE_EdgeLoadAnalytics.yaml): statistics of what the edge servers (EES) report.

// An edge site that is looked at.
struct Site {
    std::string ees_id;
    std::string base_url;
    std::string dnn;
    std::set<std::string> dnais;
};
tl::expected<std::vector<Site>, std::string> parse_sites(const nlohmann::json& setting);

// What a site said of one moment.
struct Sample {
    std::int64_t at = 0;  // milliseconds
    bool answered = true; // false: the site said nothing in its time
    std::int64_t clients = 0;
    struct Application {
        std::int64_t connections = 0;
        bool available = true;
    };
    std::map<std::string, Application> applications; // by EAS ID
};
using History = std::vector<Sample>; // in order
nlohmann::json to_json(const History& history);
History history_of(const nlohmann::json& stored);
// From the dataOutput of a DataCollectionNotif; nothing: it is not one of an EES of this project.
std::optional<Sample> sample_of(const std::string& output, std::int64_t at);

// Why an EdgeSub cannot be used. Nothing: it can.
std::optional<std::string> edge_error(const nlohmann::json& subscription);
// The AnalyticsOutputEl for an EdgeSub; nothing: no site that it is about has said anything.
std::optional<nlohmann::json> edge_analytics(const nlohmann::json& subscription,
                                             const std::vector<Site>& sites,
                                             const std::map<std::string, History>& histories);

// The EdgeNotif with it. Its member "output" is of the feature ADAE_Ext1, for which
// table 7.10.7.6-1 has no number; with that feature a subscription "shall" have analyticsId, so
// that tells it.
nlohmann::json edge_notification(const nlohmann::json& subscription, const nlohmann::json& output);
nlohmann::json edge_essence(nlohmann::json output); // without the time

class EdgeLoad {
public:
    struct Settings {
        std::vector<Site> sites;
        std::chrono::seconds period; // how often a site reports
        std::chrono::seconds window; // what the statistics are of
        std::string nrf_base;
        std::string instance_id;
        std::string callback_base;
    };
    // Throws when `kept` cannot be read.
    EdgeLoad(Settings settings, nf_config::StateMap& kept, const sbi_core::http2::TlsConfig& tls);

    std::optional<nlohmann::json> result(const nlohmann::json& subscription) const;
    // A DataCollectionNotif that came to callback_base + "/" + key. False: nobody was asked there.
    bool reported(const std::string& key, const nlohmann::json& notification);
    // Once in each period: orders the reports of the sites, and notes which did not come.
    void keep_up();

private:
    void add(const std::string& ees_id, Sample sample);
    void order(const Site& site, const std::string& key);

    const Settings settings_;
    nf_config::StateMap& kept_;
    std::map<std::string, std::string> keys_;   // in the address for a site's reports: its EES ID
    std::map<std::string, std::string> orders_; // the subscription at each EES; keep_up() only
    mutable std::mutex mutex_;
    std::map<std::string, History> histories_;  // by EES ID
    std::map<std::string, std::int64_t> heard_; // when a site reported, or this server started
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

} // namespace adaes
