#pragma once

// N47 (ADR-0919): the charging of a session that a visitor has here, with local breakout. TS 32.255
// 5.2.2.18.2 to 5.2.2.18.4: the V-SMF has a charging session at the CHF of its own network, for the
// QoS flows and without quota, and one at the CHF of the visitor's home network, for the service
// data flows and with quota.

#include "sbi_core/roaming.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "charging_sessions.hpp"

namespace smf::roaming {

// The CHFs of two networks may give the same ChargingDataRef, so the SMF knows one of another
// network as "<ref>@<mcc>-<mnc>".
std::string ref_at(const std::string& ref, const std::string& network);
struct ChargingRef {
    std::string at_chf;  // as the CHF gave it
    std::string network; // empty: of this network
};
ChargingRef charging_ref(const std::string& known_as);

// The CHFs of the partner networks.
struct HomeChfs {
    sbi_core::roaming::Settings networks;
    sbi_core::roaming::PartnerClient client;

    // The partner whose subscriber this is; nullptr: none, or of this network.
    const sbi_core::roaming::Partner* network_of(const std::string& supi) const;
    // The same, when that network's CHF is to charge sessions here.
    const sbi_core::roaming::Partner* home_of(const std::string& supi) const;
    const sbi_core::roaming::Partner* at(const std::string& network) const;
};

// The partner networks of the SMF's configuration. Its `home_plmns` may name other networks too
// (ADR-0851); the first one is its own. A partner without `chf_api_root` has home-routed sessions
// only (N16, ADR-0922). Throws std::invalid_argument for what cannot be used.
sbi_core::roaming::Settings partner_settings(const nlohmann::json& config);

// One MultipleQFIcontainer per QoS flow. What cannot be told apart by QoS flow, of a flow that
// ended before the session, goes into one without QFI.
sbi_gen::RoamingQBCInformation_Nchf_ConvergedCharging
qos_flow_usage(const std::vector<UsageFigure>& usages,
               const std::map<std::uint32_t, std::uint8_t>& qfi_of_urr,
               const std::string& report_time);

} // namespace smf::roaming
