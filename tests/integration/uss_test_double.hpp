#pragma once

// ADR-0798 (ADR-0541 step 1): a USS test double serving Naf_Authentication
// (TS29255_Naf_Authentication.yaml v1.2.0, TS 29.255 V19.3.0 4.2.2.2: POST
// {apiRoot}/naf-auth/v1/request-auth, operationId UAVAuthRequest) on an ephemeral port, and able
// to send the reauthRevokeNotification callback (4.2.2.3) to the notifyUri it was given. It is a
// test fixture, not a USS: the authentication method is whatever the test scripts. Bodies are
// plain JSON here on purpose, so the NEF's generated-type mapping is checked against the YAML's
// attribute names independently.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nf_test {

class UssTestDouble {
public:
    struct Received {
        std::string content_type;
        nlohmann::json root;                                 // UAVAuthInfo (TS 29.255)
        std::vector<sbi_core::multipart::Part> binary_parts; // AA payloads
    };
    // Returns the HTTP response for one UAVAuthRequest.
    using Script = std::function<sbi_core::http2::Response(const Received&)>;

    UssTestDouble() : server_(ioc_, "127.0.0.1", 0, tls()) {
        server_.add_route(
            "POST",
            "/naf-auth/v1/request-auth",
            [this](const sbi_core::http2::Request& req) {
                Received r;
                for (const auto& [k, v] : req.headers) {
                    if (k == "content-type") {
                        r.content_type = v;
                    }
                }
                if (sbi_core::multipart::is_multipart_related(r.content_type)) {
                    auto parts = sbi_core::multipart::parse(r.content_type, req.body);
                    if (parts.has_value() && !parts->empty()) {
                        r.root = nlohmann::json::parse((*parts)[0].body, nullptr, false);
                        r.binary_parts.assign(parts->begin() + 1, parts->end());
                    }
                } else {
                    r.root = nlohmann::json::parse(req.body, nullptr, false);
                }
                Script script;
                {
                    const std::lock_guard lock(mutex_);
                    received_.push_back(r);
                    script = script_;
                }
                if (!script) {
                    return sbi_core::http2::Response::json(500, "{}");
                }
                return script(r);
            },
            sbi_core::http2::RouteAuth::None);
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }

    ~UssTestDouble() {
        ioc_.stop();
        thread_.join();
    }

    UssTestDouble(const UssTestDouble&) = delete;
    UssTestDouble& operator=(const UssTestDouble&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }

    void set_script(Script s) {
        const std::lock_guard lock(mutex_);
        script_ = std::move(s);
    }

    std::vector<Received> received() const {
        const std::lock_guard lock(mutex_);
        return received_;
    }

    // TS 29.255 4.2.2.3: POST a ReauthRevokeNotify to the notifyUri the NEF gave.
    static sbi_core::http2::ClientResponse notify(const std::string& notify_uri,
                                                  nlohmann::json reauth_revoke_notify,
                                                  const std::string& payload = {},
                                                  const std::string& as = "hello-nf") {
        sbi_core::http2::Client client(tls(as));
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = notify_uri;
        if (payload.empty()) {
            req.headers.emplace("content-type", "application/json");
            req.body = reauth_revoke_notify.dump();
        } else {
            reauth_revoke_notify["authContainer"] =
                nlohmann::json::array({{{"authMsgPayload", {{"contentId", "a"}}}}});
            auto with_payload = multipart_response(200, reauth_revoke_notify, "a", payload);
            req.headers = std::move(with_payload.headers);
            req.body = std::move(with_payload.body);
        }
        auto resp = client.send(req);
        return resp.has_value() ? *resp : sbi_core::http2::ClientResponse{};
    }

    static sbi_core::http2::Response multipart_response(int status,
                                                        const nlohmann::json& root,
                                                        const std::string& content_id,
                                                        const std::string& payload) {
        sbi_core::multipart::Part json_part;
        json_part.content_type = "application/json";
        json_part.body = root.dump();
        sbi_core::multipart::Part bin;
        bin.content_type = "application/octet-stream";
        bin.content_id = content_id;
        bin.body = payload;
        auto e = sbi_core::multipart::encode({json_part, bin});
        sbi_core::http2::Response r;
        r.status = status;
        r.headers.emplace("content-type", e.content_type_header);
        r.body = e.body;
        return r;
    }

    static sbi_core::http2::TlsConfig tls(const std::string& who = "hello-nf") {
        return sbi_core::http2::TlsConfig{
            .cert_path = CERTS_DIR "/" + who + "/cert.pem",
            .key_path = CERTS_DIR "/" + who + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
        };
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::thread thread_;
    mutable std::mutex mutex_;
    Script script_;
    std::vector<Received> received_;
};

} // namespace nf_test
