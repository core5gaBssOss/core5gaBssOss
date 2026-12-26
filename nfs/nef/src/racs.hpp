#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <string>

#include "stores.hpp"

namespace nef {

// TS 29.122 V19.6.0 5.16, RacsParameterProvisioning, at the UCMF (N56, TS 23.502 4.15.x; ADR-0909):
// an AF's radio capabilities go to Nucmf_Provisioning, and the AF gets what the UCMF says.
class RacsProvisioning {
public:
    // `ucmf_base` empty: there is no UCMF, every request is answered with 501.
    RacsProvisioning(std::string ucmf_base,
                     std::string self_base,
                     const std::string& nrf_base,
                     const std::string& nef_instance_id,
                     sbi_core::http2::Client& client,
                     AfDocumentStore& store);
    void add_routes(sbi_core::http2::Server& server);

private:
    using Request = sbi_core::http2::Request;
    using Response = sbi_core::http2::Response;

    tl::expected<sbi_core::http2::ClientResponse, Response>
    ask(const char* method, const std::string& url, const std::string& body = {});
    Response create(const Request& req);
    Response change(const Request& req, const char* method);
    Response remove(const Request& req);

    const std::string ucmf_base_, self_base_;
    sbi_core::http2::Client& client_;
    sbi_core::OAuth2Client oauth_;
    AfDocumentStore& store_;
};

} // namespace nef
