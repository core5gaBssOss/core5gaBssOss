// ADR-0843: MO SMS from the REAL smsf process to an SMS-IWMSC over Niwmsc_SMService_MoForwardSm
// (TS 23.540 clauses 5.2.2 and 5.2.3, TS 29.579 clause 5.2.2.2.2), with a real nrf for discovery
// (NFType SMS_IWMSC, service niwmsc-smservice) and OAuth2. The SMS-IWMSC and the AMF are loopback
// HTTP/2 stand-ins; the test drives Nsmsf_SMService_UplinkSMS (`sendsms`) the way the AMF does.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "sms_core/sms.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using sms_core::Bytes;

constexpr const char* kSmsfBase = "https://127.0.0.1:7793/nsmsf-sms/v2";
constexpr const char* kImsi = "999700000000001";
constexpr const char* kIwmscInstanceId = "00000000-0000-4000-8000-0000000005c1";

// TP-DA "46708251358", TP-UD "hellohello" (GSM 7 bit).
const Bytes kSubmit = {0x11, 0x00, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00, 0x00,
                       0xAA, 0x0A, 0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};

template <typename T> class Inbox {
public:
    void push(T v) {
        const std::lock_guard<std::mutex> lock(mutex_);
        items_.push_back(std::move(v));
        cv_.notify_all();
    }
    bool wait_for(std::size_t n, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return items_.size() >= n; });
    }
    std::vector<T> take() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return items_;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<T> items_;
};

struct N1n2Call {
    json body;
    Bytes n1;
};

struct IwmscCall {
    std::string path;
    bool has_token = false;
    json json_data;
    Bytes payload;
};

sbi_core::http2::TlsConfig tls_of(const char* nf) {
    const std::string dir = std::string(CERTS_DIR) + "/" + nf;
    sbi_core::http2::TlsConfig tls;
    tls.cert_path = dir + "/cert.pem";
    tls.key_path = dir + "/key.pem";
    tls.ca_path = CERTS_DIR "/ca/ca.crt";
    return tls;
}

class Loopback {
public:
    explicit Loopback(const char* cert_nf) : server_(ioc_, "127.0.0.1", 0, tls_of(cert_nf)) {}
    ~Loopback() {
        guard_.reset();
        ioc_.stop();
        if (thread_.joinable()) {
            thread_.join();
        }
    }
    Loopback(const Loopback&) = delete;
    Loopback& operator=(const Loopback&) = delete;
    void start() {
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    unsigned short port() const { return server_.local_port(); }
    sbi_core::http2::Server& server() { return server_; }

private:
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    sbi_core::http2::Server server_;
    std::thread thread_;
};

// The AMF's n1-n2-messages resource, recording each SMS payload.
class FakeAmf : public Loopback {
public:
    FakeAmf() : Loopback("amf") {
        server().add_route("POST",
                           "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
                           [this](const sbi_core::http2::Request& req) {
                               N1n2Call call;
                               auto parts = sbi_core::multipart::parse(
                                   req.headers.find("content-type")->second, req.body);
                               if (parts && !parts->empty()) {
                                   call.body = json::parse((*parts)[0].body);
                                   for (const auto& p : *parts) {
                                       if (p.content_id && *p.content_id == "n1Message") {
                                           call.n1.assign(p.body.begin(), p.body.end());
                                       }
                                   }
                               }
                               calls.push(std::move(call));
                               return sbi_core::http2::Response::json(
                                   200, R"({"cause":"N1_N2_TRANSFER_INITIATED"})");
                           });
        start();
    }
    Inbox<N1n2Call> calls;
};

// The SMS-IWMSC's Niwmsc_SMService. `refuse_cause` empty: 200 with the SC's RP-ACK carrying an
// SMS-SUBMIT-REPORT; otherwise 403 with that ProblemDetails cause.
class FakeIwmsc : public Loopback {
public:
    explicit FakeIwmsc(std::string refuse_cause)
        : Loopback("hello-nf"), refuse_(std::move(refuse_cause)) {
        server().add_route(
            "POST",
            "/niwmsc-smservice/v1/mo-sm-infos/{supi}/sendsms",
            [this](const sbi_core::http2::Request& req) {
                IwmscCall call;
                call.path = req.path;
                call.has_token = req.headers.find("authorization") != req.headers.end();
                std::optional<sms_core::CpMessage> cp;
                if (auto parts = sbi_core::multipart::parse(
                        req.headers.find("content-type")->second, req.body);
                    parts && !parts->empty()) {
                    call.json_data = json::parse((*parts)[0].body, nullptr, false);
                    for (const auto& p : *parts) {
                        if (p.content_id &&
                            *p.content_id == call.json_data["smsPayload"].value("contentId", "")) {
                            call.payload.assign(p.body.begin(), p.body.end());
                        }
                    }
                    if (auto decoded = sms_core::decode_cp(call.payload)) {
                        cp = *decoded;
                    }
                }
                calls.push(call);
                if (!refuse_.empty()) {
                    return sbi_core::http2::problem_response(
                        403, "Forbidden", "test refusal", refuse_);
                }
                if (!cp) {
                    return sbi_core::http2::problem_response(
                        400, "Bad Request", "no CP-DATA", "SMS_PAYLOAD_ERROR");
                }
                const auto rp = sms_core::decode_rp(cp->rpdu);
                sms_core::RpMessage ack;
                ack.mti = sms_core::RpMti::AckNetworkToMs;
                ack.message_reference = rp ? rp->message_reference : 0;
                ack.user_data = sms_core::encode_submit_report_ack(
                    sms_core::encode_scts(std::chrono::system_clock::now()));
                const auto report = sms_core::encode_cp(
                    sms_core::make_cp_data_reply(*cp, sms_core::encode_rp(ack)));
                sbi_core::multipart::Part json_part;
                json_part.content_type = "application/json";
                json_part.body = R"({"smsPayload":{"contentId":"report"}})";
                sbi_core::multipart::Part bin_part;
                bin_part.content_type = "application/vnd.3gpp.sms";
                bin_part.content_id = "report";
                bin_part.body.assign(report.begin(), report.end());
                const auto encoded = sbi_core::multipart::encode({json_part, bin_part});
                sbi_core::http2::Response resp;
                resp.status = 200;
                resp.headers.emplace("content-type", encoded.content_type_header);
                resp.body = encoded.body;
                return resp;
            });
        start();
    }
    Inbox<IwmscCall> calls;

private:
    std::string refuse_;
};

// NFRegister of the stand-in as an SMS-IWMSC with its niwmsc-smservice endpoint (TS 29.510).
void register_iwmsc(unsigned short port) {
    sbi_core::http2::ClientRequest put;
    put.method = "PUT";
    put.url = std::string(nf_test::kTestNrfBase) + "/nnrf-nfm/v1/nf-instances/" + kIwmscInstanceId;
    put.headers.emplace("content-type", "application/json");
    put.body =
        json{{"nfInstanceId", kIwmscInstanceId},
             {"nfType", "SMS_IWMSC"},
             {"nfStatus", "REGISTERED"},
             {"ipv4Addresses", json::array({"127.0.0.1"})},
             {"nfServices",
              json::array({json{
                  {"serviceInstanceId", "niwmsc-1"},
                  {"serviceName", "niwmsc-smservice"},
                  {"versions",
                   json::array({json{{"apiVersionInUri", "v1"}, {"apiFullVersion", "1.2.0"}}})},
                  {"scheme", "https"},
                  {"nfServiceStatus", "REGISTERED"},
                  {"ipEndPoints",
                   json::array({json{{"ipv4Address", "127.0.0.1"}, {"port", port}}})}}})}}
            .dump();
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (const auto r = nf_test::test_af_client().send(put);
            r && (r->status == 200 || r->status == 201)) {
            return;
        }
        std::this_thread::sleep_for(100ms);
    }
    FAIL() << "could not register the SMS-IWMSC stand-in";
}

std::string write_config(unsigned short amf_port) {
    std::ifstream in(SMSF_CONFIG_TEMPLATE);
    json cfg = json::parse(in);
    cfg["amf_base_url"] = "https://127.0.0.1:" + std::to_string(amf_port);
    cfg["udm_registration_enabled"] = false; // no UDM here (ADR-0845)
    cfg["sms_charging"]["enabled"] = false;  // no CHF here (ADR-0848)
    cfg["li_poi"]["enabled"] = false;
    const std::string path = std::string(::testing::TempDir()) + "smsf_mo_iwmsc.json";
    std::ofstream(path) << cfg.dump(2);
    return path;
}

std::string fetch_token() {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=nsmsf-sms&targetNfType=SMSF";
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (auto resp = nf_test::send_token_request(req); resp && resp->status == 200) {
            return json::parse(resp->body).at("access_token").get<std::string>();
        }
        std::this_thread::sleep_for(100ms);
    }
    return "";
}

// The UE's CP-DATA (TI 2) carrying RP-DATA (RP-MR 0x2A) [SMS-SUBMIT].
Bytes ue_cp_data() {
    sms_core::RpMessage rp;
    rp.mti = sms_core::RpMti::DataMsToNetwork;
    rp.message_reference = 0x2A;
    rp.destination_address = {0x91, 0x44, 0x77, 0x58, 0x10, 0x06, 0x50};
    rp.user_data = kSubmit;
    sms_core::CpMessage cp;
    cp.ti_value = 2;
    cp.rpdu = sms_core::encode_rp(rp);
    return sms_core::encode_cp(cp);
}

// Nsmsf_SMService_Activate, then Nsmsf_SMService_UplinkSMS, as the AMF sends them.
void activate_and_send(const Bytes& payload) {
    auto client = sbi_core::http2::Client(tls_of("hello-nf"));
    const auto token = fetch_token();
    ASSERT_FALSE(token.empty());
    const std::string supi = std::string("imsi-") + kImsi;
    sbi_core::http2::ClientRequest put;
    put.method = "PUT";
    put.url = std::string(kSmsfBase) + "/ue-contexts/" + supi;
    put.headers.emplace("content-type", "application/json");
    put.headers.emplace("authorization", "Bearer " + token);
    put.body = json{{"supi", supi},
                    {"amfId", "00000000-0000-4000-8000-000000000aaa"},
                    {"accessType", "3GPP_ACCESS"}}
                   .dump();
    bool put_ok = false;
    for (int attempt = 0; attempt < 100 && !put_ok; ++attempt) {
        auto r = client.send(put);
        put_ok = r && (r->status == 201 || r->status == 204);
        if (!put_ok) {
            std::this_thread::sleep_for(100ms);
        }
    }
    ASSERT_TRUE(put_ok) << "SMServiceActivation failed";

    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json{{"smsRecordId", "rec-1"}, {"smsPayload", {{"contentId", "sms"}}}}.dump();
    sbi_core::multipart::Part bin_part;
    bin_part.content_type = "application/vnd.3gpp.sms";
    bin_part.content_id = "sms";
    bin_part.body.assign(payload.begin(), payload.end());
    const auto encoded = sbi_core::multipart::encode({json_part, bin_part});
    sbi_core::http2::ClientRequest post;
    post.method = "POST";
    post.url = std::string(kSmsfBase) + "/ue-contexts/" + supi + "/sendsms";
    post.headers.emplace("content-type", encoded.content_type_header);
    post.headers.emplace("authorization", "Bearer " + token);
    post.body = encoded.body;
    auto resp = client.send(post);
    ASSERT_TRUE(resp.has_value());
    ASSERT_EQ(resp->status, 200) << resp->body;
    EXPECT_EQ(json::parse(resp->body).at("deliveryStatus"), "SMS_DELIVERY_SMSF_ACCEPTED");
}

// The UE gets the CP-ACK, then CP-DATA carrying the RP reply as the last message.
sms_core::RpMessage rp_reply_at_ue(FakeAmf& amf) {
    EXPECT_TRUE(amf.calls.wait_for(2, 15s)) << "AMF never received CP-ACK + RP reply";
    const auto calls = amf.calls.take();
    if (calls.size() < 2) {
        return {};
    }
    EXPECT_EQ(calls[0].n1, (Bytes{0xA9, 0x04})); // CP-ACK, TI 2, flag set
    EXPECT_FALSE(calls[0].body.value("lastMsgIndication", false));
    EXPECT_TRUE(calls[1].body.value("lastMsgIndication", false));
    const auto cp = sms_core::decode_cp(calls[1].n1);
    EXPECT_TRUE(cp.has_value());
    if (!cp) {
        return {};
    }
    EXPECT_EQ(cp->type, sms_core::CpMessageType::Data);
    EXPECT_TRUE(cp->ti_flag);
    EXPECT_EQ(cp->ti_value, 2);
    const auto rp = sms_core::decode_rp(cp->rpdu);
    EXPECT_TRUE(rp.has_value());
    return rp ? *rp : sms_core::RpMessage{};
}

struct Lab {
    explicit Lab(std::string iwmsc_refusal, bool register_it = true)
        : iwmsc(std::move(iwmsc_refusal)), cfg(write_config(amf.port())) {
        ::setenv("SMSF_CONFIG_FILE", cfg.c_str(), 1);
        nrf = std::make_unique<nf_test::SpawnedProcess>(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nf_test::register_test_nf("00000000-0000-4000-8000-000000000aaa", "AMF");
        if (register_it) {
            register_iwmsc(iwmsc.port());
        }
        smsf = std::make_unique<nf_test::SpawnedProcess>(SMSF_PATH);
        ::unsetenv("SMSF_CONFIG_FILE");
        nf_test::wait_tcp_listening(7793);
    }
    FakeAmf amf;
    FakeIwmsc iwmsc;
    std::string cfg;
    std::unique_ptr<nf_test::SpawnedProcess> nrf;
    std::unique_ptr<nf_test::SpawnedProcess> smsf;
};

} // namespace

// TS 23.540 5.2.2: discovered SMS-IWMSC, MoForwardSm with the UE's CP-DATA, the SC's RP-ACK to the
// UE.
TEST(SmsfMoIwmsc, SubmitReachesTheIwmscAndItsRpAckReachesTheUe) {
    Lab lab("");
    const auto payload = ue_cp_data();
    ASSERT_NO_FATAL_FAILURE(activate_and_send(payload));

    ASSERT_TRUE(lab.iwmsc.calls.wait_for(1, 15s)) << "the SMS-IWMSC was never called";
    const auto call = lab.iwmsc.calls.take().at(0);
    EXPECT_EQ(call.path,
              std::string("/niwmsc-smservice/v1/mo-sm-infos/imsi-") + kImsi + "/sendsms");
    EXPECT_TRUE(call.has_token) << "MoForwardSm must carry an NRF token for niwmsc-smservice";
    EXPECT_TRUE(call.json_data.contains("smsPayload")) << call.json_data.dump();
    EXPECT_EQ(call.payload, payload) << "the UE's CP-DATA, as received";

    const auto rp = rp_reply_at_ue(lab.amf);
    EXPECT_EQ(rp.mti, sms_core::RpMti::AckNetworkToMs);
    EXPECT_EQ(rp.message_reference, 0x2A);
    ASSERT_TRUE(rp.user_data.has_value());
    EXPECT_EQ(sms_core::classify_tpdu((*rp.user_data)[0], sms_core::Direction::ScToMs),
              sms_core::TpduType::SubmitReport);
}

// TS 23.540 5.2.3, table 5.3.2-2: 403 SERVICE_CENTRE_CONGESTION -> RP-ERROR #42 Congestion.
TEST(SmsfMoIwmsc, IwmscRefusalBecomesTheTableRpError) {
    Lab lab("SERVICE_CENTRE_CONGESTION");
    ASSERT_NO_FATAL_FAILURE(activate_and_send(ue_cp_data()));
    ASSERT_TRUE(lab.iwmsc.calls.wait_for(1, 15s)) << "the SMS-IWMSC was never called";
    const auto rp = rp_reply_at_ue(lab.amf);
    EXPECT_EQ(rp.mti, sms_core::RpMti::ErrorNetworkToMs);
    EXPECT_EQ(rp.message_reference, 0x2A);
    EXPECT_EQ(rp.cause, 42);
}

// TS 23.540 5.2.2 step 2b: no SMS-IWMSC registered -> the SMSF's own RP-ERROR #38, as before.
TEST(SmsfMoIwmsc, NoIwmscFallsBackToTheConfiguredRpError) {
    Lab lab("", /*register_it=*/false);
    ASSERT_NO_FATAL_FAILURE(activate_and_send(ue_cp_data()));
    const auto rp = rp_reply_at_ue(lab.amf);
    EXPECT_EQ(rp.mti, sms_core::RpMti::ErrorNetworkToMs);
    EXPECT_EQ(rp.cause, 38);
    EXPECT_TRUE(lab.iwmsc.calls.take().empty());
}
