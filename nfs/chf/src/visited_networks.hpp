#pragma once

// N47 (ADR-0919): the SMFs of partner networks charge the sessions of this network's subscribers
// here, TS 32.255 5.2.2.18.

#include "sbi_core/http2_server.hpp"
#include "sbi_core/roaming.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "TS26510_CommonData_grp.hpp"

namespace chf {

struct VisitedNetworks {
    sbi_core::roaming::Settings own;     // home_plmns, sepp_certificate_names
    std::vector<nlohmann::json> visited; // visited_networks, as PlmnId

    // Whether an SMF of `network` may have this charging session: the network is a partner, says
    // that it serves the subscriber, and the subscriber is one of this network's.
    bool may_charge(const std::string& network, const nlohmann::json& charging_data) const;
};
// Throws std::invalid_argument for what cannot be used.
VisitedNetworks parse_visited_networks(const nlohmann::json& config);

// The access of partner networks: to charging sessions only, and to those that they opened.
class PartnerAccess {
public:
    using Remember = std::function<void(const std::string& ref, const std::string& network)>;
    using OpenedBy = std::function<std::optional<std::string>(const std::string& ref)>;
    PartnerAccess(VisitedNetworks networks, Remember remember, OpenedBy opened_by)
        : networks_(std::move(networks)), remember_(std::move(remember)),
          opened_by_(std::move(opened_by)) {}

    // `route` is the path template, `charging_data_path` that of the Create.
    sbi_core::http2::Response
    handle(const sbi_core::http2::Request& request,
           const std::string& route,
           const std::string& charging_data_path,
           const std::function<sbi_core::http2::Response(const sbi_core::http2::Request&)>& next)
        const;

private:
    VisitedNetworks networks_;
    Remember remember_;
    OpenedBy opened_by_;
};

// The octets that the QoS flows of a visitor carried (roamingQBCInformation); 0: none are there.
std::int64_t
qos_flow_volume(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& charging_data);

} // namespace chf
