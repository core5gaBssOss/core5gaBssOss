#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

// ADR-0740: the simulated OAM source's scenario -- which measured objects exist, the baseline of
// every measurement, the daily curve and timed scenarios. Configuration over code (CLAUDE.md
// guardrail 8): a new cell, slice, 5QI or congestion window is a config/oam-pm.json edit.

namespace oam_pm {

struct Snssai {
    int sst = 0;
    std::optional<std::string> sd; // 6 hex digits, as in TS 29.571 Snssai
};

struct FiveQiShare {
    int five_qi = 0;
    double factor = 1.0;
};

struct SnssaiShare {
    Snssai snssai;
    double factor = 1.0;
};

struct MeasuredObject {
    std::string dn;  // measObjDn, e.g. "...,ManagedElement=gnb-1,GNBDUFunction=1,NRCellDU=1"
    std::string ioc; // TS 28.552 item f) object class: NRCellDU, EP_N3 or EP_N9
    double scale = 1.0;
    std::vector<FiveQiShare> five_qis;
    std::vector<SnssaiShare> snssais;
};

struct MeasurementProfile {
    double baseline = 0.0;       // in the measurement's TS 28.552 unit
    double noise_fraction = 0.0; // uniform +/- this fraction of the value
};

struct Scenario {
    std::string name;
    std::string dn_contains;                   // empty: every measured object
    int start_minute = 0;                      // minute of the UTC day, inclusive
    int end_minute = 0;                        // exclusive
    std::map<std::string, double> multipliers; // measurement name -> factor
    bool preparation_error = false; // the period's file fails: notifyFilePreparationError
};

struct SimConfig {
    std::string system_dn;
    std::string mns_root;    // e.g. "/3GPPManagement" (TS28550/TS28532 YAML servers: MnSRoot)
    std::string mns_version; // the YAML servers' MnSVersion variable
    std::string advertised_base_url; // how consumers reach this server (fileLocation, href)
    std::int64_t min_granularity_seconds = 60;
    std::int64_t file_retention_seconds = 86400;
    std::size_t max_jobs = 0; // bounded stores (REVIEW-5ae0ef1 SUS-02)
    std::size_t max_subscriptions = 0;
    std::uint64_t seed = 0;
    std::vector<MeasuredObject> objects;
    std::map<std::string, MeasurementProfile> measurements;
    std::array<double, 24> daily_profile{};
    std::vector<Scenario> scenarios;
};

// Validates as it parses: unknown measurement names, object classes that no catalogue entry is
// measured on, malformed times or a 24-entry profile of the wrong length are errors.
tl::expected<SimConfig, std::string> parse_sim_config(const nlohmann::json& config);

void to_json(nlohmann::json& j, const Snssai& s);

} // namespace oam_pm
