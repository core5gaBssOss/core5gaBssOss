#include "visited_networks.hpp"

#include "sbi_core/json_body.hpp"

#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace chf {

using nlohmann::json;
using sbi_core::roaming::network_id;

VisitedNetworks parse_visited_networks(const json& config) {
    VisitedNetworks out;
    const auto visited = config.value("visited_networks", json::array());
    const auto own = config.value("home_plmns", json::array());
    if (own.empty()) {
        if (!visited.empty()) {
            throw std::invalid_argument("visited_networks needs this network's PLMN in home_plmns");
        }
        return out;
    }
    out.own = sbi_core::roaming::parse_settings(
        {{"home_plmns", own},
         {"sepp_certificate_names", config.value("sepp_certificate_names", json::array({"sepp"}))}},
        "");
    for (const auto& plmn : visited) {
        const auto checked = sbi_core::roaming::plmn_of_network_id(network_id(plmn));
        if (!checked.has_value() || out.own.is_home(plmn)) {
            throw std::invalid_argument("visited_networks: '" + plmn.dump() +
                                        "' is not the PLMN of another network");
        }
        out.visited.push_back(*checked);
    }
    return out;
}

bool VisitedNetworks::may_charge(const std::string& network, const json& charging_data) const {
    const auto same = [&network](const json& plmn) { return network_id(plmn) == network; };
    const auto text = [&charging_data](const char* pointer) {
        const json::json_pointer at(pointer);
        return charging_data.contains(at) ? charging_data.at(at) : json();
    };
    const auto supi = text("/subscriberIdentifier");
    return std::ranges::any_of(visited, same) &&
           same(text("/pDUSessionChargingInformation/pduSessionInformation/servingCNPlmnId")) &&
           supi.is_string() && std::ranges::any_of(own.home_plmns, [&supi](const json& plmn) {
               return supi.get<std::string>().starts_with(
                   "imsi-" + plmn.at("mcc").get<std::string>() + plmn.at("mnc").get<std::string>());
           });
}

sbi_core::http2::Response PartnerAccess::handle(
    const sbi_core::http2::Request& request,
    const std::string& route,
    const std::string& charging_data_path,
    const std::function<sbi_core::http2::Response(const sbi_core::http2::Request&)>& next) const {
    const auto from = networks_.own.sent_by_network(request);
    if (from.empty()) {
        return next(request);
    }
    const auto plmn = sbi_core::roaming::plmn_of_network_id(from);
    const auto network = plmn.has_value() ? network_id(*plmn) : from;
    const auto body = json::parse(request.body, nullptr, false);
    if ((route != charging_data_path && !route.starts_with(charging_data_path + "/")) ||
        !body.is_object() || !networks_.may_charge(network, body)) {
        return sbi_core::http2::problem_response(
            403, "Forbidden", "not for network " + network, std::nullopt);
    }
    if (const auto ref = request.path_params.find("ChargingDataRef");
        ref != request.path_params.end()) {
        if (opened_by_(ref->second) != network) {
            return sbi_core::http2::problem_response(
                404, "Not Found", "No active charging data resource " + ref->second, std::nullopt);
        }
        return next(request);
    }
    auto response = next(request);
    if (const auto location = response.headers.find("location");
        response.status == 201 && location != response.headers.end()) {
        remember_(location->second.substr(location->second.find_last_of('/') + 1), network);
    }
    return response;
}

std::int64_t
qos_flow_volume(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& charging_data) {
    std::int64_t octets = 0;
    if (charging_data.roamingQBCInformation.has_value() &&
        charging_data.roamingQBCInformation->multipleQFIcontainer.has_value()) {
        for (const auto& flow : *charging_data.roamingQBCInformation->multipleQFIcontainer) {
            octets += static_cast<std::int64_t>(flow.totalVolume.value_or(0));
        }
    }
    return octets;
}

} // namespace chf
