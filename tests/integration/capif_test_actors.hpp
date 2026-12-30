#pragma once
// An API provider domain, an API invoker and a receiver of notifications, for tests of a real CCF.

#include "sbi_core/http2_server.hpp"

#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "capif_test_client.hpp"

namespace capif_test {

inline constexpr const char* kCcf = "https://127.0.0.1:7826";
inline constexpr unsigned short kReceiverPort = 7899;

// Takes every POST and keeps it.
class Receiver {
public:
    struct Got {
        std::string path;
        json body;
    };
    Receiver()
        : server_(ioc_,
                  "127.0.0.1",
                  kReceiverPort,
                  http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                   .key_path = CERTS_DIR "/hello-nf/key.pem",
                                   .ca_path = CERTS_DIR "/ca/ca.crt",
                                   .verify = {}}) {
        for (const char* path : {"/invoker", "/events", "/aef-security/v1/revoke-authorization"}) {
            server_.add_route(
                "POST",
                path,
                [this](const http2::Request& req) {
                    {
                        const std::lock_guard lock(mutex_);
                        got_.push_back({req.path, json::parse(req.body, nullptr, false)});
                    }
                    more_.notify_all();
                    http2::Response r;
                    r.status = 204;
                    return r;
                },
                http2::RouteAuth::None);
        }
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Receiver() {
        ioc_.stop();
        thread_.join();
    }
    // The first message to `path` for which `ok` holds, taken out; null after 5 s.
    template <typename Ok> json wait(const std::string& path, Ok ok) {
        std::unique_lock lock(mutex_);
        json out;
        more_.wait_for(lock, std::chrono::seconds(5), [&] {
            for (auto it = got_.begin(); it != got_.end(); ++it) {
                if (it->path == path && ok(it->body)) {
                    out = it->body;
                    got_.erase(it);
                    return true;
                }
            }
            return false;
        });
        return out;
    }
    json event(const std::string& type) {
        return wait("/events", [&type](const json& b) { return b.value("events", "") == type; });
    }
    bool has(const std::string& type) {
        const std::lock_guard lock(mutex_);
        return std::ranges::any_of(
            got_, [&type](const Got& g) { return g.body.value("events", "") == type; });
    }

private:
    boost::asio::io_context ioc_;
    http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable more_;
    std::vector<Got> got_;
};

struct Function {
    KeyPair key;
    std::string id;
    std::unique_ptr<http2::Client> client;
    explicit Function(const std::string& name) : key(name) {}
};

// A provider domain with one function of each role.
struct Domain {
    Function amf, apf, aef;
    std::string id;
    explicit Domain(const std::string& name)
        : amf(name + "-amf"), apf(name + "-apf"), aef(name + "-aef") {
        auto bootstrap = onboarding_client();
        json funcs = json::array();
        for (const auto& [f, role] :
             {std::pair{&amf, "AMF"}, std::pair{&apf, "APF"}, std::pair{&aef, "AEF"}}) {
            funcs.push_back({{"regInfo", {{"apiProvPubKey", f->key.public_pem()}}},
                             {"apiProvFuncRole", role}});
        }
        const auto created = send(bootstrap,
                                  "POST",
                                  kRegistrations,
                                  json{{"regSec", credential()}, {"apiProvFuncs", funcs}}.dump());
        EXPECT_EQ(created.status, 201) << created.body;
        const auto dom = body_of(created);
        id = dom.value("apiProvDomId", "");
        for (const auto& f : dom["apiProvFuncs"]) {
            const auto role = f.value("apiProvFuncRole", "");
            auto& to = role == "AMF" ? amf : role == "APF" ? apf : aef;
            to.id = f.value("apiProvFuncId", "");
            to.client = std::make_unique<http2::Client>(http2::TlsConfig{
                .cert_path = write_cert(to.key, f["regInfo"].value("apiProvCert", "")),
                .key_path = (to.key.dir / "key.pem").string(),
                .ca_path = CERTS_DIR "/ca/ca.crt",
                .verify = {},
            });
        }
    }
    ~Domain() { send(*amf.client, "DELETE", std::string(kRegistrations) + "/" + id); }
    static std::string write_cert(const KeyPair& key, const std::string& pem) {
        std::ofstream(key.dir / "cert.pem") << pem;
        return (key.dir / "cert.pem").string();
    }
    // Publishes `name` at the AEF, whose own APIs are at the receiver. Gives its apiId.
    std::string publish(const std::string& name,
                        const json& methods = {"OAUTH", "PKI"},
                        const json& grants = json::array(),
                        const std::vector<std::string>& share_with = {}) const {
        json api{
            {"apiName", name},
            {"serviceAPICategory", "monitoring"},
            {"aefProfiles",
             json::array({{{"aefId", aef.id},
                           {"versions", json::array({{{"apiVersion", "v1"}}})},
                           {"protocol", "HTTP_2"},
                           {"dataFormat", "JSON"},
                           {"securityMethods", methods},
                           {"interfaceDescriptions",
                            json::array({{{"ipv4Addr", "127.0.0.1"}, {"port", kReceiverPort}}})}}})}};
        if (!grants.empty()) {
            api["aefProfiles"][0]["grantTypes"] = grants;
            api["supportedFeatures"] = "80"; // RNAA
        }
        if (!share_with.empty()) {
            api["shareableInfo"] = {{"isShareable", true}, {"capifProvDoms", share_with}};
        }
        const auto r = send(*apf.client,
                            "POST",
                            std::string(kPublished) + "/" + apf.id + "/service-apis",
                            api.dump());
        EXPECT_EQ(r.status, 201) << r.body;
        return body_of(r).value("apiId", "");
    }
};

struct Invoker {
    static inline int count = 0;
    KeyPair key{"access-invoker-" + std::to_string(++count)};
    std::string id;
    std::unique_ptr<http2::Client> client;
    std::string ccf;
    explicit Invoker(const std::vector<std::string>& api_names,
                     const std::string& onboarding_root = "https://127.0.0.1:7827",
                     std::string ccf_root = kCcf,
                     const std::string& ccf_id = "capif-ccf-lab")
        : ccf(std::move(ccf_root)) {
        auto ask = onboarding_request(key);
        json list = json::array();
        for (const auto& n : api_names) {
            list.push_back({{"apiName", n}});
        }
        ask["apiList"] = {{"serviceAPIDescriptions", list}};
        auto open = onboarding_client();
        const auto r = send(open,
                            "POST",
                            onboarding_root + "/api-invoker-management/v1/onboardedInvokers",
                            ask.dump(),
                            "application/json",
                            credential(ccf_id));
        EXPECT_EQ(r.status, 201) << r.body;
        const auto inv = body_of(r);
        id = inv.value("apiInvokerId", "");
        client = std::make_unique<http2::Client>(http2::TlsConfig{
            .cert_path = Domain::write_cert(
                key, inv["onboardingInformation"].value("apiInvokerCertificate", "")),
            .key_path = (key.dir / "key.pem").string(),
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {},
        });
    }
    std::string context_url() const {
        return ccf + "/capif-security/v1/trustedInvokers/" + id;
    }
    http2::ClientResponse negotiate(const std::string& aef_id, const json& methods) {
        return send(*client,
                    "PUT",
                    context_url(),
                    json{{"securityInfo",
                          json::array({{{"aefId", aef_id}, {"prefSecurityMethods", methods}}})},
                         {"notificationDestination",
                          "https://127.0.0.1:" + std::to_string(kReceiverPort) + "/invoker"},
                         {"supportedFeatures", "0"}}
                        .dump());
    }
    http2::ClientResponse token(const std::string& more = {}) {
        return send(*client,
                    "POST",
                    ccf + "/capif-security/v1/securities/" + id + "/token",
                    "grant_type=client_credentials&client_id=" + id + more,
                    "application/x-www-form-urlencoded");
    }
};

} // namespace capif_test
