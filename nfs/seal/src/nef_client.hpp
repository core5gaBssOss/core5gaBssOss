#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <mutex>
#include <string>
#include <tl/expected.hpp>

#include "groups.hpp"

namespace seal {

// One northbound API of the NEF (N33).
class NefClient {
public:
    struct Settings {
        std::string nef_base, af_id, nrf_base, instance_id;
    };
    // `api`: its name in the path and the scope of its token. `thing`: what it is about, in words.
    NefClient(const Settings& settings,
              const std::string& api,
              std::string thing,
              const sbi_core::http2::TlsConfig& tls);

    // A new resource of the collection `name` of this application function; its URI, and in
    // `answer` what the NEF made of it.
    tl::expected<std::string, Refusal>
    create(const std::string& name, const nlohmann::json& body, nlohmann::json* answer = nullptr);
    bool remove(const std::string& uri);              // true: it is gone
    const std::string& mine() const { return mine_; } // the path of this application function
    // 403 and 404 are those of the NEF, and everything else that is no success is 503.
    tl::expected<sbi_core::http2::ClientResponse, Refusal>
    send(const std::string& method, const std::string& url, const nlohmann::json& body);

private:
    const std::string base_, mine_, thing_;
    std::mutex mutex_; // of the two below
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client token_;
};

} // namespace seal
