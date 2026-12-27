#include "roaming_charging.hpp"

#include <algorithm>

#include "pdu_session_charging_info.hpp"

namespace smf::roaming {

using nlohmann::json;
using sbi_core::roaming::network_id;

std::string ref_at(const std::string& ref, const std::string& network) {
    return ref + "@" + network;
}

ChargingRef charging_ref(const std::string& known_as) {
    const auto at = known_as.rfind('@');
    if (at == std::string::npos) {
        return {.at_chf = known_as, .network = {}};
    }
    return {.at_chf = known_as.substr(0, at), .network = known_as.substr(at + 1)};
}

const sbi_core::roaming::Partner* HomeChfs::home_of(const std::string& supi) const {
    const auto* partner = network_of(supi);
    return partner != nullptr && partner->api_root.empty() ? nullptr : partner;
}

const sbi_core::roaming::Partner* HomeChfs::network_of(const std::string& supi) const {
    json all = networks.home_plmns;
    for (const auto& partner : networks.partners) {
        all.push_back(partner.plmn_id);
    }
    const auto home = home_plmn_of(supi, all);
    return home.has_value() ? networks.partner(*home) : nullptr;
}

const sbi_core::roaming::Partner* HomeChfs::at(const std::string& network) const {
    const auto found = std::ranges::find_if(networks.partners, [&](const auto& partner) {
        return network_id(partner.plmn_id) == network;
    });
    return found == networks.partners.end() ? nullptr : &*found;
}

sbi_core::roaming::Settings partner_settings(const json& config) {
    if (config.value("partner_networks", json::array()).empty()) {
        return {};
    }
    auto own = config;
    auto& plmns = own["home_plmns"];
    if (!plmns.is_array() || plmns.empty()) {
        throw std::invalid_argument("partner_networks needs this network's PLMN in home_plmns");
    }
    plmns = json::array({plmns.front()});
    return sbi_core::roaming::parse_settings(own, "chf_api_root", /*root_needed=*/false);
}

sbi_gen::RoamingQBCInformation_Nchf_ConvergedCharging
qos_flow_usage(const std::vector<UsageFigure>& usages,
               const std::map<std::uint32_t, std::uint8_t>& qfi_of_urr,
               const std::string& report_time) {
    struct Sum {
        std::uint64_t octets = 0;
        std::optional<std::uint64_t> seconds;
    };
    std::map<std::optional<std::uint8_t>, Sum> by_flow;
    for (const auto& usage : usages) {
        const auto qfi = usage.rating_group.has_value() ? qfi_of_urr.end() // its URR is gone
                                                        : qfi_of_urr.find(usage.urr_id);
        auto& sum = by_flow[qfi == qfi_of_urr.end() ? std::nullopt : std::optional(qfi->second)];
        sum.octets += usage.total_volume_octets;
        if (usage.duration_s.has_value()) {
            sum.seconds = sum.seconds.value_or(0) + *usage.duration_s;
        }
    }
    std::vector<sbi_gen::MultipleQFIcontainer_Nchf_ConvergedCharging> containers;
    for (const auto& [qfi, sum] : by_flow) {
        sbi_gen::MultipleQFIcontainer_Nchf_ConvergedCharging container{};
        container.localSequenceNumber = static_cast<std::int64_t>(containers.size()) + 1;
        container.totalVolume = static_cast<std::int64_t>(sum.octets);
        if (sum.seconds.has_value()) {
            container.time =
                static_cast<std::uint32_t>(std::min<std::uint64_t>(*sum.seconds, 0xFFFFFFFFULL));
        }
        if (qfi.has_value()) {
            sbi_gen::QFIContainerInformation_Nchf_ConvergedCharging flow{};
            flow.qFI = *qfi;
            flow.reportTime = report_time;
            container.qFIContainerInformation = flow;
        }
        containers.push_back(std::move(container));
    }
    sbi_gen::RoamingQBCInformation_Nchf_ConvergedCharging out{};
    out.multipleQFIcontainer = std::move(containers);
    return out;
}

} // namespace smf::roaming
