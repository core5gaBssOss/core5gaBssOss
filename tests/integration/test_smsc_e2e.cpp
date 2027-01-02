// ADR-0844: SMS phone to phone through the REAL nrf, udr, udm, smsf and smsc (TS 23.540 5.2.2 MO
// to the SMS-IWMSC, 5.1.2 MT from the SMS-GMSC, 5.1.5 + 5.1.8 an absent recipient and the UDM's
// alert). The AMF is a loopback HTTP/2 stand-in: it records each N1N2MessageTransfer (what a phone
// would receive) and the test answers for the phones through Nsmsf_SMService_UplinkSMS, as the
// AMF relays them. The SMSC's queue is a real PostgreSQL (SMSC_DATABASE_URL, default the local
// lab's 5440); without one the suite skips.
//
// The SMSF registers itself at the UDM when the AMF activates a phone (TS 23.502 4.13.3.1,
// ADR-0845): that is how SendRoutingInfoForSM finds it, and what raises the UDM's alert.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <thread>
#include <vector>

#include "sms_core/sms.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "udr_test_provisioning.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using sms_core::Bytes;

constexpr const char* kUdm = "https://127.0.0.1:7780";
constexpr const char* kUdr = "https://127.0.0.1:7781";
constexpr const char* kSmsf = "https://127.0.0.1:7793/nsmsf-sms/v2";
constexpr const char* kOperator = "99970000001"; // texts come from here
constexpr const char* kAmfId = "00000000-0000-4000-8000-000000000aaa";
// TP-UD "hellohello", GSM 7 bit (TP-UDL 10 septets).
const Bytes kUserData = {0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};

std::string database_url() {
    if (const char* env = std::getenv("SMSC_DATABASE_URL"); env != nullptr && *env != '\0') {
        return env;
    }
    std::ifstream in(SMSC_CONFIG_TEMPLATE);
    return json::parse(in).at("database_url").get<std::string>();
}

bool database_reachable() {
    try {
        pqxx::connection c(database_url());
        return c.is_open();
    } catch (const std::exception&) {
        return false;
    }
}

template <typename T> class Inbox {
public:
    void push(T v) {
        const std::lock_guard<std::mutex> lock(mutex_);
        items_.push_back(std::move(v));
        cv_.notify_all();
    }
    // The first item matching `pred` that arrives within `timeout`.
    template <typename Pred>
    std::optional<T> wait_for(Pred pred, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        std::optional<T> found;
        cv_.wait_for(lock, timeout, [&] {
            for (auto& it : items_) {
                if (!it.taken && pred(it)) {
                    it.taken = true;
                    found = it;
                    return true;
                }
            }
            return false;
        });
        return found;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<T> items_;
};

struct N1n2Call {
    std::string ue_context_id;
    json body;
    Bytes n1;
    bool taken = false;
};

sbi_core::http2::TlsConfig tls_of(const char* nf) {
    sbi_core::http2::TlsConfig tls;
    tls.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem";
    tls.key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem";
    tls.ca_path = CERTS_DIR "/ca/ca.crt";
    return tls;
}

// The AMF: n1-n2-messages (what the phone receives) and ue-reachind (REACHABLE unless the test says
// otherwise).
class FakeAmf {
public:
    FakeAmf() : server_(ioc_, "127.0.0.1", 0, tls_of("amf")) {
        server_.add_route("POST",
                          "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
                          [this](const sbi_core::http2::Request& req) {
                              N1n2Call call;
                              call.ue_context_id = req.path_params.at("ueContextId");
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
        // ADR-1011: as the CHF, what customers answer.
        server_.add_route("POST",
                          "/chf-admin/v1/strange-use/answers",
                          [this](const sbi_core::http2::Request& req) {
                              answers.push({.ue_context_id = "", .body = json::parse(req.body)});
                              sbi_core::http2::Response resp;
                              resp.status = 204;
                              return resp;
                          });
        // ADR-1106: as the CHF, what the SMS router reports.
        server_.add_route(
            "POST",
            "/nchf-convergedcharging/v3/chargingdata",
            [this](const sbi_core::http2::Request& req) {
                fees.push({.ue_context_id = "", .body = json::parse(req.body)});
                auto resp = sbi_core::http2::Response::json(
                    201,
                    R"({"invocationTimeStamp":"2027-01-02T00:00:00Z","invocationSequenceNumber":1})");
                resp.headers.emplace("location", "/nchf-convergedcharging/v3/chargingdata/1");
                return resp;
            });
        server_.add_route("PUT",
                          "/namf-mt/v1/ue-contexts/{ueContextId}/ue-reachind",
                          [this](const sbi_core::http2::Request&) {
                              return sbi_core::http2::Response::json(
                                  200,
                                  reachable ? R"({"reachability":"REACHABLE"})"
                                            : R"({"reachability":"UNREACHABLE"})");
                          });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~FakeAmf() {
        guard_.reset();
        ioc_.stop();
        thread_.join();
    }
    FakeAmf(const FakeAmf&) = delete;
    FakeAmf& operator=(const FakeAmf&) = delete;
    unsigned short port() const { return server_.local_port(); }

    // The next SMS payload the AMF was asked to send to `supi`.
    std::optional<N1n2Call> next_for(const std::string& supi, std::chrono::milliseconds limit) {
        return calls.wait_for([&](const N1n2Call& c) { return c.ue_context_id == supi; }, limit);
    }
    Inbox<N1n2Call> calls;
    Inbox<N1n2Call> answers;
    Inbox<N1n2Call> fees;
    std::atomic<bool> reachable = true;

private:
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    sbi_core::http2::Server server_;
    std::thread thread_;
};

std::string write_json(const char* template_path, const json& patch, const char* name) {
    std::ifstream in(template_path);
    json cfg = json::parse(in);
    cfg.merge_patch(patch);
    const std::string path = std::string(::testing::TempDir()) + name;
    std::ofstream(path) << cfg.dump(2);
    return path;
}

sbi_core::http2::ClientResponse send(sbi_core::http2::Client& c,
                                     const std::string& method,
                                     const std::string& url,
                                     const std::string& content_type = "",
                                     const std::string& body = "") {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    if (!content_type.empty()) {
        req.headers.emplace("content-type", content_type);
    }
    req.body = body;
    auto resp = c.send(req);
    if (!resp.has_value()) {
        sbi_core::http2::ClientResponse failed;
        failed.body = resp.error();
        return failed;
    }
    return *resp;
}

struct Subscriber {
    std::string supi;
    std::string msisdn;
    std::string gpsi() const { return "msisdn-" + msisdn; }
};

// UDR provisioning (am_data GPSI) and the GPSI -> SUPI identity data the SMS-GMSC's lookup needs.
void provision(sbi_core::http2::Client& c, const Subscriber& s) {
    const auto p = nf_test::provision_subscriber(s.supi, s.msisdn);
    ASSERT_TRUE(p.has_value()) << p.error();
    const auto ident = send(
        c,
        "PATCH",
        std::string(kUdr) + "/nudr-dr/v2/subscription-data/" + s.gpsi() + "/identity-data",
        "application/json-patch+json",
        json::array({json{{"op", "add"}, {"path", "/supiList"}, {"value", json::array({s.supi})}}})
            .dump());
    ASSERT_TRUE(ident.status == 200 || ident.status == 204) << ident.status << " " << ident.body;
}

// The AMF's Nsmsf_SMService_Activate for the UE.
void activate(sbi_core::http2::Client& c, const Subscriber& s) {
    const auto body =
        json{{"supi", s.supi}, {"amfId", kAmfId}, {"accessType", "3GPP_ACCESS"}, {"gpsi", s.gpsi()}}
            .dump();
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto r =
            send(c, "PUT", std::string(kSmsf) + "/ue-contexts/" + s.supi, "application/json", body);
        if (r.status == 201 || r.status == 204) {
            return;
        }
        std::this_thread::sleep_for(100ms);
    }
    FAIL() << "SMServiceActivation for " << s.supi << " failed";
}

// Nsmsf_SMService_UplinkSMS as the AMF relays the phone's SMS payload.
void uplink(sbi_core::http2::Client& c, const Subscriber& s, const Bytes& payload) {
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json{{"smsRecordId", "rec-1"}, {"smsPayload", {{"contentId", "sms"}}}}.dump();
    sbi_core::multipart::Part bin_part;
    bin_part.content_type = "application/vnd.3gpp.sms";
    bin_part.content_id = "sms";
    bin_part.body.assign(payload.begin(), payload.end());
    const auto encoded = sbi_core::multipart::encode({json_part, bin_part});
    const auto r = send(c,
                        "POST",
                        std::string(kSmsf) + "/ue-contexts/" + s.supi + "/sendsms",
                        encoded.content_type_header,
                        encoded.body);
    ASSERT_EQ(r.status, 200) << r.body;
}

// The phone's CP-DATA(RP-DATA [SMS-SUBMIT to `to`]), TI 1, RP-MR 0x21, TP-MR 0x07.
Bytes submit_to(const std::string& to_digits) {
    Bytes tpdu = {0x01, 0x07}; // SMS-SUBMIT, no TP-VP; TP-MR
    const auto da = sms_core::encode_tp_address(to_digits, 0x91);
    tpdu.insert(tpdu.end(), da.begin(), da.end());
    tpdu.push_back(0x00); // TP-PID
    tpdu.push_back(0x00); // TP-DCS GSM 7 bit
    tpdu.push_back(10);   // TP-UDL septets
    tpdu.insert(tpdu.end(), kUserData.begin(), kUserData.end());
    sms_core::RpMessage rp;
    rp.mti = sms_core::RpMti::DataMsToNetwork;
    rp.message_reference = 0x21;
    rp.destination_address = {0x91, 0x99, 0x79, 0x00, 0x00, 0x00, 0xF0}; // the SC, 99970000000
    rp.user_data = tpdu;
    sms_core::CpMessage cp;
    cp.ti_value = 1;
    cp.rpdu = sms_core::encode_rp(rp);
    return sms_core::encode_cp(cp);
}

struct Lab {
    FakeAmf amf;
    std::string smsf_cfg =
        write_json(SMSF_CONFIG_TEMPLATE,
                   json{{"amf_base_url", "https://127.0.0.1:" + std::to_string(amf.port())},
                        {"li_poi", {{"enabled", false}}},
                        {"sms_charging", {{"enabled", false}}}}, // no CHF here (ADR-0848)
                   "smsc_e2e_smsf.json");
    // retry_seconds far beyond the test: an absent recipient is reached only through the alert.
    std::string smsc_cfg =
        write_json(SMSC_CONFIG_TEMPLATE,
                   json{{"database_url", database_url()},
                        {"operator_messages",
                         {{"enabled", true},
                          {"number", kOperator},
                          {"answers_url",
                           "https://127.0.0.1:" + std::to_string(amf.port()) +
                               "/chf-admin/v1/strange-use/answers"}}},
                        {"delivery", {{"poll_interval_ms", 200}, {"retry_seconds", 3600}}}},
                   "smsc_e2e_smsc.json");
    // ADR-1106: these numbers get SMS through the SMS router.
    std::string udm_cfg = write_json(
        UDM_CONFIG_TEMPLATE,
        json{{"sms_routing",
              {{"router", "LISTED"},
               {"private_numbers",
                json::array({{{"first", "99971860000000"}, {"last", "99971869999999"}}})}}}},
        "smsc_e2e_udm.json");
    std::string router_cfg = write_json(
        SMSROUTER_CONFIG_TEMPLATE,
        json{{"charging", {{"chf_base_url", "https://127.0.0.1:" + std::to_string(amf.port())}}}},
        "smsc_e2e_smsrouter.json");
    std::optional<nf_test::SpawnedProcess> nrf, udr, udm, smsf, smsc, smsrouter;
    sbi_core::http2::Client client{tls_of("hello-nf")};

    Lab() {
        nrf.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        nf_test::register_test_nf(kAmfId, "AMF");
        udr.emplace(UDR_PATH);
        nf_test::wait_tcp_listening(7781);
        ::setenv("UDM_CONFIG_FILE", udm_cfg.c_str(), 1);
        udm.emplace(UDM_PATH);
        ::unsetenv("UDM_CONFIG_FILE");
        ::setenv("SMSROUTER_CONFIG_FILE", router_cfg.c_str(), 1);
        smsrouter.emplace(SMSROUTER_PATH);
        ::unsetenv("SMSROUTER_CONFIG_FILE");
        nf_test::wait_tcp_listening(7780);
        ::setenv("SMSF_CONFIG_FILE", smsf_cfg.c_str(), 1);
        smsf.emplace(SMSF_PATH);
        ::unsetenv("SMSF_CONFIG_FILE");
        nf_test::wait_tcp_listening(7793);
        ::setenv("SMSC_CONFIG_FILE", smsc_cfg.c_str(), 1);
        smsc.emplace(SMSC_PATH);
        ::unsetenv("SMSC_CONFIG_FILE");
        nf_test::wait_tcp_listening(7832);
        EXPECT_TRUE(nf_test::wait_registered("UDM", "nudm-ueau")); // the SMSF asks it
        EXPECT_TRUE(nf_test::wait_registered("SMS_ROUTER", "nrouter-smservice"));
        EXPECT_TRUE(nf_test::wait_registered("SMSF", "nsmsf-sms"));
        nf_test::attach_test_tokens(client);
    }
};

std::string run_digits() {
    return std::to_string(1000000 + ::getpid() % 1000000).substr(1); // 6 digits, this run only
}

// The queue row of the newest message for `recipient_gpsi` once it reaches `state`.
std::string wait_state(const std::string& recipient_gpsi,
                       const std::string& state,
                       std::chrono::seconds limit) {
    const auto until = std::chrono::steady_clock::now() + limit;
    std::string seen;
    while (std::chrono::steady_clock::now() < until) {
        pqxx::connection c(database_url());
        pqxx::work txn(c);
        const auto r = txn.exec(
            "SELECT state FROM sms_message WHERE recipient_gpsi = $1 ORDER BY id DESC LIMIT 1",
            pqxx::params{recipient_gpsi});
        seen = r.empty() ? "" : r[0][0].as<std::string>();
        if (seen == state) {
            return seen;
        }
        std::this_thread::sleep_for(200ms);
    }
    return seen;
}

bool alert_recorded(const std::string& recipient_gpsi, std::chrono::seconds limit) {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < until) {
        pqxx::connection c(database_url());
        pqxx::work txn(c);
        if (!txn.exec("SELECT 1 FROM sms_alert WHERE recipient_gpsi = $1 AND event_type = "
                      "'UE_REACHABILITY_FOR_SMS'",
                      pqxx::params{recipient_gpsi})
                 .empty()) {
            return true;
        }
        std::this_thread::sleep_for(200ms);
    }
    return false;
}

// The sender gets its CP-ACK and then the SC's RP-ACK [SMS-SUBMIT-REPORT].
void expect_submit_accepted(FakeAmf& amf, const Subscriber& from) {
    const auto ack = amf.next_for(from.supi, 15s);
    ASSERT_TRUE(ack.has_value()) << "no CP-ACK to the sender";
    EXPECT_EQ(sms_core::decode_cp(ack->n1)->type, sms_core::CpMessageType::Ack);
    const auto report = amf.next_for(from.supi, 15s);
    ASSERT_TRUE(report.has_value()) << "no RP reply to the sender";
    EXPECT_TRUE(report->body.value("lastMsgIndication", false));
    const auto cp = sms_core::decode_cp(report->n1);
    ASSERT_TRUE(cp.has_value());
    const auto rp = sms_core::decode_rp(cp->rpdu);
    ASSERT_TRUE(rp.has_value());
    EXPECT_EQ(rp->mti, sms_core::RpMti::AckNetworkToMs)
        << "the SC refused: cause " << int(rp->cause.value_or(0));
    EXPECT_EQ(rp->message_reference, 0x21);
}

// The recipient's phone gets the SMS-DELIVER, acknowledges it and the SMSC marks it delivered.
void expect_delivered(Lab& lab, const Subscriber& from, const Subscriber& to) {
    const auto down = lab.amf.next_for(to.supi, 20s);
    ASSERT_TRUE(down.has_value()) << "the recipient never got the SMS";
    const auto cp = sms_core::decode_cp(down->n1);
    ASSERT_TRUE(cp.has_value());
    ASSERT_EQ(cp->type, sms_core::CpMessageType::Data);
    const auto rp = sms_core::decode_rp(cp->rpdu);
    ASSERT_TRUE(rp.has_value());
    EXPECT_EQ(rp->mti, sms_core::RpMti::DataNetworkToMs);
    EXPECT_EQ(rp->originator_address, (Bytes{0x91, 0x99, 0x79, 0x00, 0x00, 0x00, 0xF0}))
        << "RP-OA = SC";
    ASSERT_TRUE(rp->user_data.has_value());
    const auto& tpdu = *rp->user_data;
    EXPECT_EQ(sms_core::classify_tpdu(tpdu[0], sms_core::Direction::ScToMs),
              sms_core::TpduType::Deliver);
    const auto mt = sms_core::decode_mt_tpdu(tpdu);
    ASSERT_TRUE(mt.has_value()) << mt.error();
    ASSERT_TRUE(mt->originating.has_value());
    EXPECT_EQ(mt->originating->digits, from.msisdn) << "TP-OA = the sender's MSISDN";
    ASSERT_GE(tpdu.size(), kUserData.size());
    EXPECT_EQ(Bytes(tpdu.end() - static_cast<std::ptrdiff_t>(kUserData.size()), tpdu.end()),
              kUserData);
    EXPECT_EQ(tpdu[tpdu.size() - kUserData.size() - 1], 10) << "TP-UDL as submitted";

    // The phone: CP-ACK, then CP-DATA(RP-ACK [SMS-DELIVER-REPORT]).
    ASSERT_NO_FATAL_FAILURE(
        uplink(lab.client, to, sms_core::encode_cp(sms_core::make_cp_ack(*cp))));
    sms_core::RpMessage ack;
    ack.mti = sms_core::RpMti::AckMsToNetwork;
    ack.message_reference = rp->message_reference;
    ack.user_data = Bytes{0x00, 0x00};
    ASSERT_NO_FATAL_FAILURE(
        uplink(lab.client,
               to,
               sms_core::encode_cp(sms_core::make_cp_data_reply(*cp, sms_core::encode_rp(ack)))));
    EXPECT_EQ(wait_state(to.gpsi(), "delivered", 20s), "delivered");
}

} // namespace

TEST(SmscEndToEnd, PhoneToPhoneThroughTheSmsc) {
    if (!database_reachable()) {
        GTEST_SKIP() << "no SMSC PostgreSQL at " << database_url();
    }
    Lab lab;
    const auto run = run_digits();
    const Subscriber a{"imsi-999708844" + run, "99971844" + run};
    const Subscriber b{"imsi-999708845" + run, "99971845" + run};
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, a));
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, b));
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, a));
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, b));

    ASSERT_NO_FATAL_FAILURE(uplink(lab.client, a, submit_to(b.msisdn)));
    ASSERT_NO_FATAL_FAILURE(expect_submit_accepted(lab.amf, a));
    ASSERT_NO_FATAL_FAILURE(expect_delivered(lab, a, b));
}

TEST(SmscEndToEnd, AbsentRecipientGetsTheMessageWhenTheUdmAlerts) {
    if (!database_reachable()) {
        GTEST_SKIP() << "no SMSC PostgreSQL at " << database_url();
    }
    Lab lab;
    const auto run = run_digits();
    const Subscriber a{"imsi-999708846" + run, "99971846" + run};
    const Subscriber c{"imsi-999708847" + run, "99971847" + run};
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, a));
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, c));
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, a));

    // C's phone has not registered: no SMSF registered for C: TS 23.540 5.1.5 steps 4 and 11.
    ASSERT_NO_FATAL_FAILURE(uplink(lab.client, a, submit_to(c.msisdn)));
    ASSERT_NO_FATAL_FAILURE(expect_submit_accepted(lab.amf, a));
    ASSERT_TRUE(alert_recorded(c.gpsi(), 20s)) << "the SMS-GMSC never subscribed at the UDM";
    EXPECT_EQ(wait_state(c.gpsi(), "pending", 5s), "pending");
    EXPECT_FALSE(lab.amf.next_for(c.supi, 1s).has_value())
        << "delivered before the UE was reachable";

    // 5.1.8: C's phone registers, so the SMSF does; the UDM notifies, the SMS-GMSC delivers.
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, c));
    ASSERT_NO_FATAL_FAILURE(expect_delivered(lab, a, c));
}

// ADR-1106, TS 23.540 5.1.3: who asks where a private customer is learns only the SMS router. The
// SMS goes through it, and the CHF hears of one SMS with the fee's rating group.
TEST(SmscEndToEnd, APrivateCustomerGetsSmsThroughTheRouter) {
    if (!database_reachable()) {
        GTEST_SKIP() << "no SMSC PostgreSQL at " << database_url();
    }
    Lab lab;
    const auto run = run_digits();
    const Subscriber a{"imsi-999708852" + run, "99971852" + run};
    const Subscriber p{"imsi-999708860" + run, "99971860" + run};
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, a));
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, p));
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, a));
    const auto where = [&](const Subscriber& s) {
        return send(lab.client,
                    "POST",
                    std::string(kUdm) + "/nudm-uecm/v1/" + s.gpsi() +
                        "/registrations/send-routing-info-sm",
                    "application/json",
                    "{}");
    };
    const auto absent = where(p);
    EXPECT_EQ(absent.status, 404);
    EXPECT_EQ(json::parse(absent.body).value("cause", ""), "ABSENT_SUBSCRIBER_SM");
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, p));

    const auto open = where(a);
    ASSERT_EQ(open.status, 200) << open.body;
    EXPECT_TRUE(json::parse(open.body).contains("smsf3Gpp"));
    const auto hidden = where(p);
    ASSERT_EQ(hidden.status, 200) << hidden.body;
    const auto told = json::parse(hidden.body);
    EXPECT_EQ(told.size(), 1U) << told;
    EXPECT_TRUE(told.at("smsRouter").contains("nfInstanceId")) << told;
    EXPECT_FALSE(hidden.body.contains(p.supi.substr(5))) << told;

    ASSERT_NO_FATAL_FAILURE(uplink(lab.client, a, submit_to(p.msisdn)));
    ASSERT_NO_FATAL_FAILURE(expect_submit_accepted(lab.amf, a));
    ASSERT_NO_FATAL_FAILURE(expect_delivered(lab, a, p));
    EXPECT_EQ(wait_state(p.gpsi(), "delivered", 10s), "delivered");
    const auto fee = lab.amf.fees.wait_for([](const N1n2Call&) { return true; }, 10s);
    ASSERT_TRUE(fee) << "the CHF heard nothing";
    EXPECT_EQ(fee->body.at("subscriberIdentifier"), p.supi);
    EXPECT_EQ(fee->body.at("oneTimeEventType"), "PEC");
    const auto& usage = fee->body.at("multipleUnitUsage").at(0);
    EXPECT_EQ(usage.at("ratingGroup"), 36);
    EXPECT_EQ(usage.at("usedUnitContainer").at(0).at("serviceSpecificUnits"), 1);
    EXPECT_FALSE(lab.amf.fees.wait_for([](const N1n2Call&) { return true; }, 1s)) << "once";

    // The router is gone: the SMS waits, and nobody is told where the customer is instead.
    lab.smsrouter.reset();
    const auto without = where(p);
    EXPECT_EQ(without.status, 500);
    EXPECT_FALSE(without.body.contains("smsf")) << without.body;
}

// The recipient's phone was registered and went out of reach; its UE SMS context stays. When it
// registers again the SMSF tells the UDM (ADR-0845), else only the SC's retry timer would help.
TEST(SmscEndToEnd, ReturningRecipientGetsTheMessageWhenTheUdmAlerts) {
    if (!database_reachable()) {
        GTEST_SKIP() << "no SMSC PostgreSQL at " << database_url();
    }
    Lab lab;
    const auto run = run_digits();
    const Subscriber a{"imsi-999708850" + run, "99971850" + run};
    const Subscriber d{"imsi-999708851" + run, "99971851" + run};
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, a));
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, d));
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, a));
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, d));

    lab.amf.reachable = false;
    ASSERT_NO_FATAL_FAILURE(uplink(lab.client, a, submit_to(d.msisdn)));
    ASSERT_NO_FATAL_FAILURE(expect_submit_accepted(lab.amf, a));
    ASSERT_TRUE(alert_recorded(d.gpsi(), 20s)) << "the SMS-GMSC never subscribed at the UDM";
    EXPECT_FALSE(lab.amf.next_for(d.supi, 1s).has_value()) << "delivered to a phone out of reach";

    lab.amf.reachable = true;
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, d));
    ASSERT_NO_FATAL_FAILURE(expect_delivered(lab, a, d));
}

TEST(SmscEndToEnd, UnknownRecipientFails) {
    if (!database_reachable()) {
        GTEST_SKIP() << "no SMSC PostgreSQL at " << database_url();
    }
    Lab lab;
    const auto run = run_digits();
    const Subscriber a{"imsi-999708848" + run, "99971848" + run};
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, a));
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, a));
    const std::string nobody = "99971849" + run;
    ASSERT_NO_FATAL_FAILURE(uplink(lab.client, a, submit_to(nobody)));
    ASSERT_NO_FATAL_FAILURE(expect_submit_accepted(lab.amf, a));
    EXPECT_EQ(wait_state("msisdn-" + nobody, "failed", 20s), "failed");
}

// ADR-1011: a text of the operator reaches the phone, and what its user answers comes back.
TEST(SmscEndToEnd, ATextOfTheOperatorAndTheAnswer) {
    if (!database_reachable()) {
        GTEST_SKIP() << "no SMSC PostgreSQL at " << database_url();
    }
    Lab lab;
    const Subscriber a{"imsi-999708848" + run_digits(), "99971848" + run_digits()};
    ASSERT_NO_FATAL_FAILURE(provision(lab.client, a));
    ASSERT_NO_FATAL_FAILURE(activate(lab.client, a));
    sbi_core::OAuth2Client tokens(nf_test::test_af_client(),
                                  std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                  nf_test::kTestAfInstanceId,
                                  "smsc-admin",
                                  "SMS_IWMSC");
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return tokens.get_bearer_token().has_value(); }, 20s));
    const auto tell = [&](const json& body, bool with_token = true) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7832/smsc-admin/v1/messages";
        req.headers.emplace("content-type", "application/json");
        if (with_token) {
            req.headers.emplace("authorization", "Bearer " + *tokens.get_bearer_token());
        }
        req.body = body.dump();
        const auto resp = nf_test::test_af_client().send(req);
        return resp.has_value() ? static_cast<int>(resp->status) : 0;
    };
    EXPECT_EQ(tell({{"supi", a.supi}, {"text", "hellohello"}}, false), 401);
    EXPECT_EQ(tell({{"supi", a.supi}, {"text", std::string(161, 'a')}}), 400);
    EXPECT_EQ(tell({{"supi", a.supi}}), 400);
    ASSERT_EQ(tell({{"supi", a.supi}, {"text", "hellohello"}}), 202);
    ASSERT_NO_FATAL_FAILURE(expect_delivered(lab, {.supi = "", .msisdn = kOperator}, a));

    while (lab.amf.next_for(a.supi, 500ms).has_value()) { // what is left of the text
    }
    ASSERT_NO_FATAL_FAILURE(uplink(lab.client, a, submit_to(kOperator)));
    ASSERT_NO_FATAL_FAILURE(expect_submit_accepted(lab.amf, a));
    const auto answer = lab.amf.answers.wait_for([](const auto&) { return true; }, 15s);
    ASSERT_TRUE(answer.has_value());
    EXPECT_EQ(answer->body, (json{{"supi", a.supi}, {"text", "hellohello"}}));
}
