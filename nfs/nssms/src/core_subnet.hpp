// Network slice subnets of the 5G core, made of the slices of its NSSF, NSACF and AMFs: what a
// CNSliceSubnetProfile (TS 28.541 6.3.22) asks for becomes pLMNInfoList and nsacfInfoSnssai of the
// functions (TS 28.531 7.3, 7.11; ADR-0935).
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "mns_core/prov_mns.hpp"
#include "mns_core/slice_producer.hpp"
#include "nf_config/state_map.hpp"

namespace nssms {

struct ManagedFunction {
    std::string dn;       // of a NssfFunction, NsacfFunction or AmfFunction
    std::string mns_root; // {MnSRoot} of its ProvMnS
};

// What this core can do for slices; absent: no profile may ask for it.
struct Capabilities {
    std::optional<double> dl_latency_ms;
    std::optional<double> ul_latency_ms;
    nlohmann::json dl_throughput = nullptr; // XLThpt, per slice subnet
    nlohmann::json ul_throughput = nullptr;
    nlohmann::json tracking_areas = nullptr; // TaiList
    std::optional<std::int64_t> max_ues;     // of all slice subnets together
    std::optional<std::int64_t> max_pdu_sessions;
};

struct Settings {
    std::string base_dn;
    nlohmann::json plmn_id;
    std::vector<ManagedFunction> functions; // changed in this order
    Capabilities capabilities;
};
// `base_dn`, `plmn_id`, `managed_functions` and `capabilities`; throws std::invalid_argument.
Settings parse_settings(const nlohmann::json& config);
// The attributes of NetworkSliceSubnetProviderCapabilities.
nlohmann::json capability_attributes(const Capabilities& capabilities);

class CoreSubnets final : public mns::Realizer {
public:
    // `state` keeps, for each function, which slices are there because of this manager: it never
    // touches one that somebody configured there.
    CoreSubnets(Settings settings, mns::Send send, nf_config::StateMap* state);

    mns::Result<std::string> key_of(const nlohmann::json& profile) const override;
    bool shared(const nlohmann::json& profile) const override;
    std::optional<std::string> infeasible(const nlohmann::json& profile,
                                          const std::vector<nlohmann::json>& others) const override;
    std::map<std::string, mns::Outcome>
    apply(const std::vector<mns::SliceInstance>& wanted) override;

private:
    struct Slice {
        nlohmann::json snssai;
        std::string instance;
        std::optional<std::int64_t> max_ues;
        std::optional<std::int64_t> max_pdu_sessions;
    };
    using Slices = std::map<std::string, Slice>; // by S-NSSAI
    Slices slices_of(const std::vector<mns::SliceInstance>& wanted) const;
    nlohmann::json entry_for(const std::string& function_class, const Slice& slice) const;
    void remember(const std::string& function, std::set<std::string> slices);

    const Settings settings_;
    const mns::Send send_;
    nf_config::StateMap* const state_;
    std::map<std::string, std::set<std::string>> ours_; // by function
};

} // namespace nssms
