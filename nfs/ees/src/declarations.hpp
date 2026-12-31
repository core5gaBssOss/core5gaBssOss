#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "registrations.hpp"
#include "ue_tracking/resources.hpp"

namespace ees {

// What a phone's edge client tells of the server it has chosen:
// Eees_EASInformationProvisioning_Declare, TS 24.558 V19.5.0 5.7
// (TS24558_Eees_EASInformationProvisioning.yaml).

// Why an EASInfoProvReq cannot be used. Nothing: it can.
std::optional<std::string> declaration_error(const nlohmann::json& request);

// The server that the request selects, by its EAS ID and, when it has one, its address.
const Registrations::Registration*
selected(const nlohmann::json& request, const std::vector<Registrations::Registration>& servers);

// The ways of moving an application (ACRScenario) that the client, its application, this EES and
// the server have in common, in the order of the client.
nlohmann::json common_ways(const nlohmann::json& request,
                           const nlohmann::json& ees_profile,
                           const nlohmann::json& server_profile);

// The common server of a group of phones, which the ECS keeps for all EESs: TS 29.558 6.4
// (TS29558_Eecs_EASInfoManagement.yaml).
class CommonServers {
public:
    struct Settings {
        std::string ecs_base;
        std::string nrf_base;
        std::string instance_id;
        std::string self_base;
        std::string ees_id;
    };
    CommonServers(Settings settings,
                  ue_tracking::Resources& mine,
                  const sbi_core::http2::TlsConfig& tls);

    // Makes `server` the common one of the group, unless it has one. The CommonEASBinding that
    // holds.
    tl::expected<nlohmann::json, std::string> settle(const std::string& group,
                                                     const Registrations::Registration& server);
    // Takes the bindings away whose server is not registered here any more.
    void clean(const Registrations& servers);

private:
    std::optional<sbi_core::http2::ClientResponse>
    call(const char* method, const std::string& url, const std::string& body);

    const Settings settings_;
    ue_tracking::Resources& mine_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

} // namespace ees
