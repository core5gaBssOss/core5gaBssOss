#pragma once

// ADR-1102: 3gpp-ims-pp, TS 29.522 V19.8.0 4.4.48 and 5.44 (TS29522_ImsParamProvision.yaml): the
// card of a company for the calls of its numbers. An IMS AS checks and keeps it
// (Nimsas_ImsParameterProvision, TS 29.175 5.6).

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

#include "mbs_tmgi.hpp"
#include "nf_config/state_map.hpp"
#include "ue_tracking/resources.hpp"

namespace nef {

class ImsParameters {
public:
    using Response = sbi_core::http2::Response;
    struct Settings {
        std::string self_base;
        std::string nrf_base;
        std::size_t most = 0;
        std::size_t most_of_one = 0;
    };
    // Throws when `kept` cannot be read.
    ImsParameters(nf_config::StateMap& kept, Settings settings, MbsTmgis::Send send);

    // `caller`: who has the token. What one made, others do not see. Bodies are ImsPpData.
    Response create(const std::string& caller, const nlohmann::json& wanted);
    Response list(const std::string& caller) const;
    Response get(const std::string& caller, const std::string& id) const;
    Response
    replace(const std::string& caller, const std::string& id, const nlohmann::json& wanted);
    Response patch(const std::string& caller, const std::string& id, const nlohmann::json& changes);
    Response remove(const std::string& caller, const std::string& id);

private:
    std::optional<nlohmann::json> mine(const std::string& caller, const std::string& id) const;
    // Whether another resource has the user of `wanted` already.
    bool is_taken(const nlohmann::json& wanted, const std::string& but) const;
    // At an IMS AS; what went wrong, if anything. `method`: PUT or DELETE.
    std::optional<Response> at_ims_as(const char* method, const nlohmann::json& data) const;

    const Settings settings_;
    const MbsTmgis::Send send_;
    ue_tracking::Resources kept_; // {"caller", "data": ImsPpData}
};

} // namespace nef
