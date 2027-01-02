#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <mutex>
#include <optional>
#include <string>

#include "stores.hpp"

// ADR-1088: an AF's 5G VN groups (5G LAN), TS 29.522 V19.8.0 4.4.15, are made at the UDM with
// Nudm_ParameterProvision (TS29503_Nudm_PP.yaml) before the AF hears that they exist.
namespace nef {

// 5GVnGroupConfiguration of the UDM for a 5GLanParameters of the AF.
nlohmann::json vn_group_configuration(const std::string& af, const nlohmann::json& params);

class VnGroupProvision {
public:
    using Response = sbi_core::http2::Response;
    using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& method, const std::string& url, const nlohmann::json& body)>;
    VnGroupProvision(std::string udm_base, AfDocumentStore& documents, Send send)
        : udm_base_(std::move(udm_base)), documents_(documents), send_(std::move(send)) {}

    // The refusal; nothing when the group is at the UDM. Another AF's group is not taken over.
    // `id`: what the store made for it. Refused: nothing is kept.
    std::optional<Response>
    create(const std::string& af, const std::string& id, const nlohmann::json& document);
    // `wanted`: the whole new document, after a PUT or a PATCH.
    Response replace(const std::string& af, const std::string& id, const nlohmann::json& wanted);
    Response end(const std::string& af, const std::string& id);

private:
    std::optional<Response> make(const std::string& af, const nlohmann::json& document);
    std::string url_of(const nlohmann::json& document) const;

    const std::string udm_base_;
    AfDocumentStore& documents_;
    const Send send_;
    std::mutex changing_;
};

} // namespace nef
