// Network slices made of slice subnets: what a ServiceProfile (TS 28.541 6.3.3) asks for becomes a
// SliceProfile at the manager of the 5G core's slice subnets (TS 28.531 7.2, 7.3; ADR-0936).
#pragma once

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "mns_core/prov_mns.hpp"
#include "mns_core/slice_producer.hpp"
#include "nf_config/state_map.hpp"

namespace nsms {

struct Settings {
    std::string base_dn;
    nlohmann::json plmn_id;
    std::string subnet_manager; // {MnSRoot} of the core's slice subnets
    std::string subnet_base_dn; // its base_dn
    // What the radio and the transport network need of a latency (ms), as the operator declares
    // it: no manager says so here. Absent: no profile may ask for one.
    std::optional<double> other_dl_latency_ms;
    std::optional<double> other_ul_latency_ms;
};
// `base_dn`, `plmn_id`, `core_subnet_manager` and `radio_and_transport`; throws
// std::invalid_argument.
Settings parse_settings(const nlohmann::json& config);

// The core's part of a valid ServiceProfile; the error says what cannot be promised.
tl::expected<nlohmann::json, std::string> slice_profile_of(const Settings& settings,
                                                           const nlohmann::json& service_profile);

class EndToEndSlices final : public mns::Realizer {
public:
    // `state` keeps which controllers at the subnet manager are of this manager.
    EndToEndSlices(Settings settings, mns::Send send, nf_config::StateMap* state);

    mns::Result<std::string> key_of(const nlohmann::json& profile) const override;
    bool shared(const nlohmann::json& profile) const override;
    // Asks the subnet manager, with a FeasibilityCheckAndReservationJob; makes the change there
    // when it is one of a profile that it has.
    std::optional<std::string> infeasible(const nlohmann::json& profile,
                                          const std::vector<nlohmann::json>& others) const override;
    std::map<std::string, mns::Outcome>
    apply(const std::vector<mns::SliceInstance>& wanted) override;

private:
    std::string controller(const std::string& profile_id) const;
    mns::Outcome place(const std::string& profile_id, const nlohmann::json& service_profile);

    const Settings settings_;
    const mns::ProvClient subnets_;
    nf_config::StateMap* const state_;
    std::set<std::string> placed_; // IDs of ServiceProfiles
};

} // namespace nsms
