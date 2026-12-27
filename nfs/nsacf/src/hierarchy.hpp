#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "stores.hpp"

// Several NSACFs, one limit (ADR-0914).
//
// N99, TS 23.501 5.15.11.1.2 and 5.15.11.2.2, TS 23.502 4.2.11.2a and 4.2.11.4a: each NSACF of the
// network admits up to its local maximum. This is a share of the slice's maximum that the primary
// NSACF hands out. An NSACF whose share is used up asks the primary, which raises the share or
// refuses. A UE that was admitted in another service area before gets an entry at the primary when
// there is no share left (quota-based control; threshold-based control is not built).
//
// N97, TS 23.502 4.2.11.5: for the slice of a roamer's home network the maximum comes from the
// (primary) NSACF there: once with Nnsacf_NSAC_QuotaUpdate, or a new one whenever it is used up, in
// the mode "VPLMN with HPLMN assistance".
namespace nsacf {

struct PartnerSlice {
    std::int64_t first_ues = 0; // what QuotaUpdate gives
    std::int64_t max_ues = 0;   // the most with assistance
    std::int64_t first_pdus = 0;
    std::int64_t max_pdus = 0;
};

struct Partner {
    std::string plmn;           // "99971", MCC and MNC
    std::string nsacf_base_url; // of its primary NSACF; empty: its roamers are not admitted
    std::map<std::string, PartnerSlice> slices; // of this network, for our customers there
};

struct HierarchySettings {
    std::string primary_base_url; // empty: this NSACF is the primary, or the only one
    std::string service_area;
    std::vector<std::string> primary_for_areas;
    std::int64_t ues_per_request = 10;
    std::int64_t pdus_per_request = 20;
    std::int64_t reserved_percent = 10; // for UEs that move between areas
    std::int64_t rebalance_seconds = 10;
    std::vector<std::string> home_plmns;
    std::vector<Partner> partners;

    const Partner* partner(const std::string& plmn) const;
    bool is_home(const std::string& plmn) const;
};

// Throws std::invalid_argument for settings that cannot be used.
HierarchySettings parse_hierarchy(const nlohmann::json& config);

// "99970" of {"mcc": "999", "mnc": "70"}.
std::string plmn_text(const nlohmann::json& plmn_id);
nlohmann::json plmn_json(const std::string& plmn);

// One AcuOperationItem and what it is about.
struct Operation {
    Kind kind = Kind::Ues;
    std::string supi;
    std::string an_type;
    std::int64_t pdu_session_id = 0;
    nlohmann::json item; // AcuOperationItem
    // The NF Instance ID when another NSACF asks for a share.
    std::optional<std::string> from_nsacf;

    std::string entry() const;
};

struct Outcome {
    enum class Result { Admitted, Refused, UnknownSlice } result = Result::Refused;
    std::optional<std::int64_t> new_maximum; // the caller's new share: it admits by itself
};

// What another NSACF answered.
struct Answer {
    enum class Result { Trouble, Admitted, Refused, UnknownSlice } result = Result::Trouble;
    std::optional<std::int64_t> new_maximum;
};

// The other NSACFs, over SBI (peers.cpp) or in a test.
struct Peers {
    std::function<Answer(const std::string& base_url, const Operation&)> ask;
    // Nnsacf_NSAC_QuotaUpdate for the UEs of `serving_plmn`.
    std::function<std::optional<std::int64_t>(
        const std::string& base_url, const nlohmann::json& snssai, Kind, const std::string& plmn)>
        quota;
    // Nnsacf_NSAC_LocalNumberUpdate.
    std::function<bool(
        const std::string& base_url, const nlohmann::json& snssai, Kind, std::int64_t)>
        set_maximum;
    // Nnsacf_SliceEventExposure_Subscribe with an immediate report.
    std::function<std::optional<std::int64_t>(
        const std::string& base_url, const nlohmann::json& snssai, Kind)>
        count;
    struct Nsacf {
        std::string instance_id;
        std::string base_url;
        std::vector<std::string> service_areas;
    };
    // The NSACFs that the NRF knows; nullopt when it gives no answer.
    std::function<std::optional<std::vector<Nsacf>>()> discover;
};

class Admission {
public:
    Admission(HierarchySettings settings, SliceAdmissionStore& store, Peers peers);

    // Thread-safe. Waits for the primary or the home network when a share is used up, never for an
    // NSACF below: that one may be waiting for us.
    Outcome increase(const Operation& operation);
    void decrease(const Operation& operation);

    // What a serving network may admit of our customers; nullopt: no agreement for this slice.
    std::optional<std::int64_t>
    partner_quota(const std::string& serving_plmn, const std::string& slice, Kind kind);

    // Whether this is another NSACF of this network, by its registration at the NRF: a
    // PduACRequestData does not say what its sender is.
    bool is_nsacf(const std::string& instance_id);

    // One round at the primary: learns what the NSACFs hold, takes unused shares back when a slice
    // gets full, and frees the shares of NSACFs that are gone. Returns the number of shares
    // changed.
    int rebalance();
    bool ready() const { return ready_; }

    // The store's key: another network's slices have its PLMN in front.
    std::string key_of(const nlohmann::json& item) const;

private:
    Outcome share_for(const Operation& operation, const std::string& key);
    // Asks above for a higher maximum of our own, and stores it. `growing_` is held.
    Answer raise_own(const Operation& operation, const std::string& key);
    std::int64_t reserve(Kind kind, const std::string& key) const;
    std::int64_t step(Kind kind) const;

    HierarchySettings settings_;
    SliceAdmissionStore& store_;
    Peers peers_;
    std::mutex growing_; // one question at a time, so that waiting requests use its answer
    std::mutex known_mutex_;
    std::map<std::string, bool> known_;  // instance ID: an NSACF or not
    std::map<std::string, int> missing_; // rounds without the NSACF at the NRF
    std::set<std::string> learned_;      // NSACFs whose shares were read since the start
    std::set<std::string> fetched_;      // what QuotaUpdate gave already
    std::atomic<bool> ready_; // the first round is over: shares given before a restart are known
};

} // namespace nsacf
