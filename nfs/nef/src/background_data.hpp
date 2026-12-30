#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "stores.hpp"

// ADR-1016: background data transfer for an AF (TS 29.522 V19.8.0 4.4.4, 4.4.16). The PCF offers
// the time windows (TS 29.554), and one that was chosen is applied to a customer or a group in the
// UDR.
namespace nef {

class BackgroundData {
public:
    using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& method, const std::string& url, const nlohmann::json& body)>;
    struct Bases {
        std::string pcf, udm, udr;
    };
    BackgroundData(Bases bases, AfDocumentStore& negotiations, AfDocumentStore& applied, Send send)
        : bases_(std::move(bases)), negotiations_(negotiations), applied_(applied),
          send_(std::move(send)) {}

    using Response = sbi_core::http2::Response;
    // `id`: what the store made for `wanted`. Refused: nothing is kept.
    Response negotiate(const std::string& af, const std::string& id, nlohmann::json wanted);
    Response replace(const std::string& af, const std::string& id, nlohmann::json wanted);
    Response change(const std::string& af, const std::string& id, const nlohmann::json& patch);
    Response end(const std::string& af, const std::string& id);

    Response apply(const std::string& af, const std::string& id, const nlohmann::json& wanted);
    Response apply_other(const std::string& af, const std::string& id, const nlohmann::json& patch);
    Response end_applied(const std::string& af, const std::string& id);

private:
    // Fills `bdt` with what the PCF offers. A refusal, if there is one.
    std::optional<Response>
    ask_pcf(const std::string& af, nlohmann::json& bdt, std::string& resource);
    std::optional<std::string> resource_of(const std::string& id);
    std::string url_of(const std::string& id) const;

    const Bases bases_;
    AfDocumentStore& negotiations_;
    AfDocumentStore& applied_;
    const Send send_;
    std::mutex mutex_;
    std::map<std::string, std::string> at_pcf_; // the URI there, by our subscription
};

} // namespace nef
