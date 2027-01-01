#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace ees {

// An application's server in the cloud (CAS), where it goes when no edge site has one.
struct CloudServer {
    std::string eas_id;
    nlohmann::json end_point; // EndPoint, as phones and servers name it
    std::string base_url;     // where it serves Ecas_SelectedEES
};
tl::expected<std::vector<CloudServer>, std::string> parse_cloud_servers(const nlohmann::json& set);

// Tells such a server which EES a phone had, when its application goes there: selected EES
// declaration, TS 23.558 V19.10.0 8.8.3.10, TS 29.558 V19.8.0 6A.2 (TS29558_Ecas_SelectedEES.yaml).
class CloudServers {
public:
    CloudServers(std::vector<CloudServer> servers,
                 nlohmann::json self, // seleEesId and seleEndpoint
                 const std::string& nrf_base,
                 const std::string& instance_id,
                 const sbi_core::http2::TlsConfig& tls);

    // The server at `end_point`; nullptr: that is none of them.
    const CloudServer* find(const nlohmann::json& end_point) const;
    // Waits for the answer: not for the thread of a request. One that is not taken is lost.
    void tell(const CloudServer& server, const std::string& ue_id, const std::string& ac_id);

private:
    const std::vector<CloudServer> servers_;
    const nlohmann::json self_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

} // namespace ees
