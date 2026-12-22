// ADR-0845: the real smsf (and a real nrf for the tokens) towards a stand-in UDM on N21:
// TS 23.502 4.13.3.1 steps 7a-7c and 4.13.3.2, TS 29.540 5.2.2.2.2 and 5.2.2.3. The stand-in
// records each request in order and answers what the test sets, so the refusals and their rollback
// can be tested; the real UDM and UDR take the same calls in test_smsc_e2e.cpp. The AMF is a
// stand-in that records the SMS payloads for the UE.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "TS26510_CommonData_grp.hpp" // SmsfRegistration (TS29503_Nudm_UECM.yaml)
#include "sms_core/sms.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using sms_core::Bytes;

constexpr const char* kSmsf = "https://127.0.0.1:7793/nsmsf-sms/v2/ue-contexts/";
constexpr const char* kSupi = "imsi-999700000008450";
const std::string kUecm = std::string("/nudm-uecm/v1/") + kSupi + "/registrations/";
const std::string kPut3gpp = "PUT " + kUecm + "smsf-3gpp-access";
const std::string kPutNon3gpp = "PUT " + kUecm + "smsf-non-3gpp-access";
const std::string kDel3gpp = "DELETE " + kUecm + "smsf-3gpp-access";
const std::string kDelNon3gpp = "DELETE " + kUecm + "smsf-non-3gpp-access";
const std::string kGetSms = std::string("GET /nudm-sdm/v2/") + kSupi + "/sms-mng-data";

sbi_core::http2::TlsConfig tls_of(const char* nf) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt"};
}

sbi_core::http2::Response problem(int status, const std::string& cause) {
    sbi_core::http2::Response r;
    r.status = status;
    r.headers.emplace("content-type", "application/problem+json");
    r.body = json{{"status", status}, {"cause", cause}}.dump();
    return r;
}

// Serves the UDM's and the AMF's routes the SMSF uses.
class Peers {
public:
    Peers() : server_(ioc_, "127.0.0.1", 0, tls_of("udm")) {
        for (const std::string access : {"smsf-3gpp-access", "smsf-non-3gpp-access"}) {
            const auto path = "/nudm-uecm/v1/{ueId}/registrations/" + access;
            const auto real = "/registrations/" + access;
            server_.add_route("PUT", path, [this, real](const sbi_core::http2::Request& req) {
                note("PUT /nudm-uecm/v1/" + req.path_params.at("ueId") + real, req);
                const std::lock_guard<std::mutex> lock(mutex_);
                bodies_.push_back(json::parse(req.body));
                if (registration_status != 201) {
                    return problem(registration_status, registration_cause);
                }
                return sbi_core::http2::Response::json(201, req.body);
            });
            server_.add_route("DELETE", path, [this, real](const sbi_core::http2::Request& req) {
                note("DELETE /nudm-uecm/v1/" + req.path_params.at("ueId") + real, req);
                sbi_core::http2::Response r;
                r.status = 204;
                return r;
            });
        }
        server_.add_route(
            "GET", "/nudm-sdm/v2/{supi}/sms-mng-data", [this](const sbi_core::http2::Request& req) {
                note("GET /nudm-sdm/v2/" + req.path_params.at("supi") + "/sms-mng-data", req);
                const std::lock_guard<std::mutex> lock(mutex_);
                return subscription.is_null()
                           ? problem(404, "DATA_NOT_FOUND")
                           : sbi_core::http2::Response::json(200, subscription.dump());
            });
        server_.add_route("POST",
                          "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
                          [this](const sbi_core::http2::Request& req) {
                              const auto parts = sbi_core::multipart::parse(
                                  req.headers.find("content-type")->second, req.body);
                              if (parts) {
                                  const std::lock_guard<std::mutex> lock(mutex_);
                                  for (const auto& p : *parts) {
                                      if (p.content_id && *p.content_id == "n1Message") {
                                          n1_.emplace_back(p.body.begin(), p.body.end());
                                      }
                                  }
                              }
                              return sbi_core::http2::Response::json(
                                  200, R"({"cause":"N1_N2_TRANSFER_INITIATED"})");
                          });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Peers() {
        guard_.reset();
        ioc_.stop();
        thread_.join();
    }
    Peers(const Peers&) = delete;
    Peers& operator=(const Peers&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    void set_registration(int status, std::string cause) {
        const std::lock_guard<std::mutex> lock(mutex_);
        registration_status = status;
        registration_cause = std::move(cause);
    }
    void set_subscription(json data) {
        const std::lock_guard<std::mutex> lock(mutex_);
        subscription = std::move(data);
    }
    // The requests since the last call, in order.
    std::vector<std::string> take_calls() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(calls_, {});
    }
    std::vector<json> bodies() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return bodies_;
    }
    std::vector<Bytes> n1_messages() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return n1_;
    }
    int without_token() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return without_token_;
    }

private:
    void note(std::string call, const sbi_core::http2::Request& req) {
        const std::lock_guard<std::mutex> lock(mutex_);
        calls_.push_back(std::move(call));
        if (req.headers.find("authorization") == req.headers.end()) {
            ++without_token_;
        }
    }
    std::mutex mutex_;
    int registration_status = 201;
    std::string registration_cause;
    json subscription = {{"mtSmsSubscribed", true}, {"moSmsSubscribed", true}};
    std::vector<std::string> calls_;
    std::vector<json> bodies_;
    std::vector<Bytes> n1_;
    int without_token_ = 0;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    sbi_core::http2::Server server_;
    std::thread thread_;
};

class SmsfUdmRegistration : public ::testing::Test {
protected:
    void start(bool allow_without_subscription = false) {
        std::ifstream in(SMSF_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["udm_base_url"] = peers.base();
        cfg["amf_base_url"] = peers.base();
        cfg["li_poi"]["enabled"] = false;
        cfg["allow_without_sms_subscription_data"] = allow_without_subscription;
        const std::string path = std::string(::testing::TempDir()) + "smsf_udm_registration.json";
        std::ofstream(path) << cfg.dump(2);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        // The NRF issues nudm-* tokens only while a UDM is registered.
        nf_test::register_test_nf("00000000-0000-4000-8000-000000000845", "UDM");
        nf_test::register_test_nf("00000000-0000-4000-8000-000000000846", "AMF");
        ::setenv("SMSF_CONFIG_FILE", path.c_str(), 1);
        smsf_.emplace(SMSF_PATH);
        ::unsetenv("SMSF_CONFIG_FILE");
        nf_test::wait_tcp_listening(7793);
        nf_test::attach_test_tokens(client);
        // Ready once a Deactivate for an unknown user gets its 404 ...
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] { return send("DELETE", "imsi-999700000008459").status == 404; }, 20s));
        // ... and the SMSF, registered at the NRF, sends the UDM a token.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto before = peers.without_token();
                activate("imsi-999700000008458", {"3GPP_ACCESS"});
                send("DELETE", "imsi-999700000008458");
                return !peers.take_calls().empty() && peers.without_token() == before;
            },
            20s))
            << "no access token on N21";
        tokenless_at_start = peers.without_token();
        bodies_at_start = peers.bodies().size();
    }
    void TearDown() override {
        EXPECT_EQ(peers.without_token(), tokenless_at_start) << "a call on N21 without a token";
    }

    sbi_core::http2::ClientResponse send(const std::string& method,
                                         const std::string& path,
                                         const std::string& type = "",
                                         const std::string& body = "") {
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = kSmsf + path;
        if (!type.empty()) {
            req.headers.emplace("content-type", type);
        }
        req.body = body;
        auto r = client.send(req);
        return r ? *r : sbi_core::http2::ClientResponse{};
    }
    sbi_core::http2::ClientResponse activate(const std::string& supi,
                                             const std::vector<std::string>& access) {
        json body{{"supi", supi},
                  {"amfId", "00000000-0000-4000-8000-000000000845"},
                  {"accessType", access.at(0)}};
        if (access.size() > 1) {
            body["additionalAccessType"] = access[1];
        }
        return send("PUT", supi, "application/json", body.dump());
    }
    sbi_core::http2::ClientResponse
    send_sms(const std::string& operation, json first_part, const Bytes& payload) {
        first_part["smsPayload"] = json{{"contentId", "sms"}};
        sbi_core::multipart::Part j;
        j.content_type = "application/json";
        j.body = first_part.dump();
        sbi_core::multipart::Part b;
        b.content_type = "application/vnd.3gpp.sms";
        b.content_id = "sms";
        b.body.assign(payload.begin(), payload.end());
        const auto e = sbi_core::multipart::encode({j, b});
        return send("POST", std::string(kSupi) + "/" + operation, e.content_type_header, e.body);
    }
    static std::string cause_of(const sbi_core::http2::ClientResponse& r) {
        const auto j = json::parse(r.body, nullptr, false);
        return j.is_object() ? j.value("cause", "") : "";
    }

    Peers peers;
    sbi_core::http2::Client client{tls_of("hello-nf")};
    int tokenless_at_start = 0;
    std::size_t bodies_at_start = 0;

private:
    std::optional<nf_test::SpawnedProcess> nrf_, smsf_;
};

using Calls = std::vector<std::string>;

// CP-DATA(RP-DATA [SMS-SUBMIT]) from the phone, or [SMS-DELIVER] from the SMS-GMSC.
Bytes sms_payload(sms_core::RpMti mti) {
    sms_core::RpMessage rp;
    rp.mti = mti;
    rp.message_reference = 0x21;
    const Bytes sc = {0x91, 0x99, 0x79, 0x00, 0x00, 0x00, 0xF0};
    if (mti == sms_core::RpMti::DataMsToNetwork) {
        rp.destination_address = sc;
        rp.user_data = Bytes{0x11, 0x00, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00, 0x00,
                             0xAA, 0x0A, 0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};
    } else {
        rp.originator_address = sc;
        rp.user_data = Bytes{0x04, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00,
                             0x00, 0x62, 0x01, 0x41, 0x21, 0x43, 0x65, 0x00, 0x0A, 0xE8,
                             0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};
    }
    sms_core::CpMessage cp;
    cp.ti_value = 1;
    cp.rpdu = sms_core::encode_rp(rp);
    return sms_core::encode_cp(cp);
}

} // namespace

TEST_F(SmsfUdmRegistration, RegistersEachAccessTypeOnceAndDeregistersIt) {
    ASSERT_NO_FATAL_FAILURE(start());
    EXPECT_EQ(activate(kSupi, {"3GPP_ACCESS"}).status, 201);
    EXPECT_EQ(peers.take_calls(), (Calls{kPut3gpp, kGetSms}));
    const auto bodies = peers.bodies();
    ASSERT_GT(bodies.size(), bodies_at_start);
    const auto reg = bodies.back().get<sbi_gen::SmsfRegistration>(); // mandatory IEs present
    EXPECT_EQ(json(reg.plmnId), (json{{"mcc", "999"}, {"mnc", "70"}}));
    EXPECT_EQ(reg.smsfSbiSupInd, true) << "TS 29.503 5.3.2.2.5: shall be included";
    EXPECT_FALSE(bodies.back().at("smsfInstanceId").get<std::string>().empty());

    // Same access type again (a new AMF): the context only changes at the SMSF.
    EXPECT_EQ(activate(kSupi, {"3GPP_ACCESS"}).status, 204);
    EXPECT_EQ(peers.take_calls(), Calls{});
    // TS 29.540 5.2.2.2.2 step 2c: an additional access type.
    EXPECT_EQ(activate(kSupi, {"3GPP_ACCESS", "NON_3GPP_ACCESS"}).status, 204);
    EXPECT_EQ(peers.take_calls(), (Calls{kPutNon3gpp, kGetSms}));
    // 5.2.2.3.3 step 2a: one access type left.
    EXPECT_EQ(activate(kSupi, {"NON_3GPP_ACCESS"}).status, 204);
    EXPECT_EQ(peers.take_calls(), Calls{kDel3gpp});
    // TS 23.502 4.13.3.2.
    EXPECT_EQ(send("DELETE", kSupi).status, 204);
    EXPECT_EQ(peers.take_calls(), Calls{kDelNon3gpp});
    EXPECT_EQ(send("DELETE", kSupi).status, 404);
    EXPECT_EQ(peers.take_calls(), Calls{});
}

TEST_F(SmsfUdmRegistration, RefusalsLeaveNoContextAndNoRegistration) {
    ASSERT_NO_FATAL_FAILURE(start());
    peers.set_registration(404, "USER_NOT_FOUND");
    auto r = activate(kSupi, {"3GPP_ACCESS"});
    EXPECT_EQ(r.status, 404);
    EXPECT_EQ(cause_of(r), "USER_NOT_FOUND");
    EXPECT_EQ(peers.take_calls(), Calls{kPut3gpp});

    peers.set_registration(503, "NF_CONGESTION");
    r = activate(kSupi, {"3GPP_ACCESS"});
    EXPECT_EQ(r.status, 500);
    EXPECT_EQ(cause_of(r), "SYSTEM_FAILURE");
    EXPECT_EQ(peers.take_calls(), Calls{kPut3gpp});

    // Registered, then neither direction is subscribed: both registrations are taken back.
    peers.set_registration(201, "");
    peers.set_subscription({{"mtSmsSubscribed", false}, {"moSmsSubscribed", false}});
    r = activate(kSupi, {"3GPP_ACCESS", "NON_3GPP_ACCESS"});
    EXPECT_EQ(r.status, 403);
    EXPECT_EQ(cause_of(r), "SERVICE_NOT_ALLOWED");
    EXPECT_EQ(peers.take_calls(), (Calls{kPut3gpp, kPutNon3gpp, kGetSms, kDel3gpp, kDelNon3gpp}));

    // No subscription data at all, with the policy that requires it.
    peers.set_subscription(nullptr);
    r = activate(kSupi, {"3GPP_ACCESS"});
    EXPECT_EQ(r.status, 403);
    EXPECT_EQ(cause_of(r), "SERVICE_NOT_ALLOWED");
    EXPECT_EQ(peers.take_calls(), (Calls{kPut3gpp, kGetSms, kDel3gpp}));

    EXPECT_EQ(send("DELETE", kSupi).status, 404) << "a refused user has a UE SMS context";
}

TEST_F(SmsfUdmRegistration, MissingSubscriptionDataIsAllowedByPolicy) {
    ASSERT_NO_FATAL_FAILURE(start(/*allow_without_subscription=*/true));
    peers.set_subscription(nullptr);
    EXPECT_EQ(activate(kSupi, {"3GPP_ACCESS"}).status, 201);
    EXPECT_EQ(peers.take_calls(), (Calls{kPut3gpp, kGetSms}));
}

TEST_F(SmsfUdmRegistration, TheSubscriptionDecidesEachDirection) {
    ASSERT_NO_FATAL_FAILURE(start());
    peers.set_subscription({{"mtSmsSubscribed", true}, {"moSmsBarringAll", true}});
    ASSERT_EQ(activate(kSupi, {"3GPP_ACCESS"}).status, 201);
    ASSERT_EQ(send_sms("sendsms",
                       json{{"smsRecordId", "r1"}},
                       sms_payload(sms_core::RpMti::DataMsToNetwork))
                  .status,
              200);
    // CP-ACK, then RP-ERROR #8 Operator determined barring.
    ASSERT_TRUE(nf_test::wait_until_ready([this] { return peers.n1_messages().size() >= 2; }, 15s));
    const auto cp = sms_core::decode_cp(peers.n1_messages().at(1));
    ASSERT_TRUE(cp.has_value());
    const auto rp = sms_core::decode_rp(cp->rpdu);
    ASSERT_TRUE(rp.has_value());
    EXPECT_EQ(rp->mti, sms_core::RpMti::ErrorNetworkToMs);
    EXPECT_EQ(rp->cause, 8);

    ASSERT_EQ(send("DELETE", kSupi).status, 204);
    peers.set_subscription({{"mtSmsBarringAll", true}, {"moSmsSubscribed", true}});
    ASSERT_EQ(activate(kSupi, {"3GPP_ACCESS"}).status, 201);
    const auto mt =
        send_sms("send-mt-sms", json::object(), sms_payload(sms_core::RpMti::DataNetworkToMs));
    EXPECT_EQ(mt.status, 403) << mt.body;
    EXPECT_EQ(cause_of(mt), "SERVICE_NOT_ALLOWED");
}
