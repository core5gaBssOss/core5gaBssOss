#include "nf_profile.hpp"

namespace smf {

using nlohmann::json;

json nf_profile(const std::string& nf_instance_id,
                const std::string& ipv4,
                std::uint16_t port,
                int heartbeat_seconds,
                const json& served_slices) {
    // Every service this SMF has routes for: the NRF grants a token only for a service listed here.
    // apiFullVersion: info.version of TS29502_Nsmf_PDUSession.yaml, TS29508_Nsmf_EventExposure.yaml
    // and TS29542_Nsmf_NIDD.yaml.
    json services = json::array();
    for (const auto& [name, version] : {std::pair{"nsmf-pdusession", "1.4.0"},
                                        std::pair{"nsmf-event-exposure", "1.4.1"},
                                        std::pair{"nsmf-nidd", "1.3.0"}}) {
        services.push_back(
            {{"serviceInstanceId", name},
             {"serviceName", name},
             {"versions", {{{"apiVersionInUri", "v1"}, {"apiFullVersion", version}}}},
             {"scheme", "https"},
             {"nfServiceStatus", "REGISTERED"},
             {"ipEndPoints", {{{"ipv4Address", ipv4}, {"transport", "TCP"}, {"port", port}}}}});
    }
    json profile{{"nfInstanceId", nf_instance_id},
                 {"nfType", "SMF"},
                 {"nfStatus", "REGISTERED"},
                 {"ipv4Addresses", json::array({ipv4})},
                 {"heartBeatTimer", heartbeat_seconds},
                 {"nfServices", std::move(services)}};
    if (!served_slices.empty()) {
        json slices = json::array();
        json items = json::array();
        for (const auto& served : served_slices) {
            json dnns = json::array();
            for (const auto& dnn : served.at("dnns")) {
                dnns.push_back({{"dnn", dnn}});
            }
            slices.push_back(served.at("sNssai"));
            items.push_back({{"sNssai", served.at("sNssai")}, {"dnnSmfInfoList", std::move(dnns)}});
        }
        profile["sNssais"] = std::move(slices);
        profile["smfInfo"] = {{"sNssaiSmfInfoList", std::move(items)}};
    }
    return profile;
}

} // namespace smf
