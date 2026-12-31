// ADR-0848: SMS charging on N46 (TS 32.274 clause 5.4), through the real nrf, smsf and chf. The
// AMF with its phone, the SMS centre, the product catalogue and the balance management are scripted
// here; the balance keeps what is held and what is spent, so each test ends on the money.
// The price is 5.00 for 100 SMS, so one SMS costs 0.05.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <sw/redis++/redis++.h>
#include <thread>
#include <vector>

#include "one_time_event.hpp"
#include "sms_charging.hpp"
#include "sms_core/sms.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using sms_core::Bytes;
namespace http2 = sbi_core::http2;

constexpr const char* kSmsf = "https://127.0.0.1:7793/nsmsf-sms/v2/ue-contexts/";
constexpr const char* kCharging = "https://127.0.0.1:7784/nchf-convergedcharging/v3/chargingdata";
constexpr const char* kSupi = "imsi-999700000008480";
constexpr double kOneSms = 0.05;

http2::TlsConfig tls_of(const char* nf) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// TS 23.040 TPDUs: to / from +46708251358, "hellohello"; TP-DCS 0.
const Bytes kSubmit = {0x11, 0x07, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00, 0x00,
                       0xAA, 0x0A, 0xE8, 0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};
const Bytes kDeliver = {0x04, 0x0B, 0x91, 0x64, 0x07, 0x28, 0x15, 0x53, 0xF8, 0x00,
                        0x00, 0x62, 0x01, 0x41, 0x21, 0x43, 0x65, 0x00, 0x0A, 0xE8,
                        0x32, 0x9B, 0xFD, 0x46, 0x97, 0xD9, 0xEC, 0x37};

Bytes from_phone(const sms_core::RpMessage& rp, std::uint8_t ti, bool ti_flag) {
    sms_core::CpMessage cp;
    cp.ti_flag = ti_flag;
    cp.ti_value = ti;
    cp.rpdu = sms_core::encode_rp(rp);
    return sms_core::encode_cp(cp);
}

Bytes sms_data(sms_core::RpMti mti, Bytes deliver = kDeliver) {
    sms_core::RpMessage rp;
    rp.mti = mti;
    rp.message_reference = 0x21;
    const Bytes sc = {0x91, 0x99, 0x79, 0x00, 0x00, 0x00, 0xF0}; // +999700000000
    const bool mo = mti == sms_core::RpMti::DataMsToNetwork;
    (mo ? rp.destination_address : rp.originator_address) = sc;
    rp.user_data = mo ? kSubmit : std::move(deliver);
    return from_phone(rp, 1, false);
}

std::string multipart_sms(json first, const Bytes& payload, std::string& content_type) {
    first["smsPayload"] = json{{"contentId", "sms"}};
    sbi_core::multipart::Part j;
    j.content_type = "application/json";
    j.body = first.dump();
    sbi_core::multipart::Part b;
    b.content_type = "application/vnd.3gpp.sms";
    b.content_id = "sms";
    b.body.assign(payload.begin(), payload.end());
    auto e = sbi_core::multipart::encode({j, b});
    content_type = e.content_type_header;
    return e.body;
}

std::optional<Bytes> binary_part(const http2::Request& req) {
    const auto parts =
        sbi_core::multipart::parse(req.headers.find("content-type")->second, req.body);
    if (parts) {
        for (const auto& p : *parts) {
            if (p.content_type.starts_with("application/vnd.3gpp") && !p.body.empty()) {
                return Bytes(p.body.begin(), p.body.end());
            }
        }
    }
    return std::nullopt;
}

class Peers {
public:
    Peers() : server_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        add_bss();
        server_.add_route("POST",
                          "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
                          [this](const http2::Request& req) {
                              if (const auto n1 = binary_part(req)) {
                                  const std::lock_guard<std::mutex> lock(mutex_);
                                  downlink_.push_back(*n1);
                              }
                              return http2::Response::json(
                                  200, R"({"cause":"N1_N2_TRANSFER_INITIATED"})");
                          });
        server_.add_route("PUT",
                          "/namf-mt/v1/ue-contexts/{ueContextId}/ue-reachind",
                          [this](const http2::Request&) {
                              return http2::Response::json(
                                  200,
                                  reachable ? R"({"reachability":"REACHABLE"})"
                                            : R"({"reachability":"UNREACHABLE"})");
                          });
        server_.add_route("POST",
                          "/niwmsc-smservice/v1/mo-sm-infos/{supi}/sendsms",
                          [this](const http2::Request& req) { return service_centre(req); });
        server_.start();
        for (int i = 0; i < 4; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~Peers() {
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    Peers(const Peers&) = delete;
    Peers& operator=(const Peers&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    std::vector<Bytes> downlink() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return downlink_;
    }
    double held() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return held_;
    }
    double spent() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return spent_;
    }

    std::atomic<bool> reachable{true};
    std::atomic<bool> centre_accepts{true};
    std::atomic<bool> balance_up{true};
    std::atomic<int> balance_answers_to_lose{0}; // done, but answered with a 500
    std::atomic<std::chrono::milliseconds> balance_delay{0ms};
    // `event` happens when an SMS is accepted and not acknowledged. Waits for a running one to end.
    void at_the_centre(std::function<void()> event) {
        const std::lock_guard lock(event_mutex_);
        while_at_the_centre_ = std::move(event);
    }
    std::atomic<double> credit{1.0};
    std::atomic<bool> late_is_free{false}; // before start()
    std::atomic<int> centre_messages{0};
    std::atomic<int> reservations{0};

private:
    void add_bss() {
        const std::string catalog = "/tmf-api/productCatalogManagement/v4";
        const std::string prepay = "/tmf-api/prepayBalanceManagement/v4";
        const json price{
            {"id", "price-sms"},
            {"name", "SMS pack"},
            {"price", {{"value", 5.0}, {"unit", "EUR"}}},
            {"unitOfMeasure", {{"amount", 100.0}, {"units", "unit"}}},
            {"prodSpecCharValueUse",
             json::array({{{"name", "ratingGroup"},
                           {"productSpecCharacteristicValue", json::array({{{"value", 5}}})}}})}};
        const json offering{{"id", "offering-sms"},
                            {"name", "SMS"},
                            {"isSellable", true},
                            {"lifecycleStatus", "Active"},
                            {"productOfferingPrice", json::array({{{"id", "price-sms"}}})}};
        const auto ok = [](const json& body) {
            return
                [body](const http2::Request&) { return http2::Response::json(200, body.dump()); };
        };
        server_.add_route("GET", catalog + "/productOffering", ok(json::array({offering})));
        const auto shown = [this, price] {
            auto now = price;
            if (late_is_free) {
                now["prodSpecCharValueUse"].push_back(
                    {{"name", "chargedIf"},
                     {"productSpecCharacteristicValue",
                      json::array({{{"value", {{"fact", "late"}, {"isNot", true}}}}})}});
            }
            return now;
        };
        server_.add_route("GET", catalog + "/productOfferingPrice", [shown](const http2::Request&) {
            return http2::Response::json(200, json::array({shown()}).dump());
        });
        server_.add_route(
            "GET", catalog + "/productOfferingPrice/{id}", [shown](const http2::Request&) {
                return http2::Response::json(200, shown().dump());
            });
        server_.add_route("GET", prepay + "/bucket", [this](const http2::Request&) {
            return http2::Response::json(balance_up ? 200 : 500, "[]");
        });
        server_.add_route("POST", prepay + "/reserveBalance", [this](const http2::Request& req) {
            if (!balance_up) {
                return http2::Response::json(500, "{}");
            }
            auto body = json::parse(req.body);
            const double amount = body.at("amount").at("amount").get<double>();
            if (amount > 0) {
                std::this_thread::sleep_for(balance_delay.load());
            }
            const std::lock_guard<std::mutex> lock(mutex_);
            if (const auto first = answered_.find(key_of(req)); first != answered_.end()) {
                return first->second;
            }
            const bool covered = amount <= credit - spent_ - held_ + 1e-9;
            if (covered) {
                held_ += amount;
                reservations += amount > 0 ? 1 : 0;
            }
            body["id"] = "r";
            body["status"] = covered ? "completed" : "failed";
            return answer(req, body);
        });
        server_.add_route("POST", prepay + "/adjustBalance", [this](const http2::Request& req) {
            if (!balance_up) {
                return http2::Response::json(500, "{}");
            }
            auto body = json::parse(req.body);
            const std::lock_guard<std::mutex> lock(mutex_);
            if (const auto first = answered_.find(key_of(req)); first != answered_.end()) {
                return first->second;
            }
            spent_ -= body.at("amount").at("amount").get<double>();
            body["id"] = "a";
            body["status"] = "completed";
            return answer(req, body);
        });
    }

    static std::string key_of(const http2::Request& req) {
        const auto it = req.headers.find("idempotency-key");
        return it == req.headers.end() ? "none" : it->second;
    }
    // As the balance management: a repeated request gets the first answer. Holds mutex_.
    http2::Response answer(const http2::Request& req, const json& body) {
        auto resp = http2::Response::json(201, body.dump());
        if (key_of(req) != "none") {
            answered_.emplace(key_of(req), resp);
            if (balance_answers_to_lose > 0) {
                --balance_answers_to_lose;
                return http2::Response::json(500, "{}");
            }
        }
        return resp;
    }

    http2::Response service_centre(const http2::Request& req) {
        {
            const std::lock_guard lock(event_mutex_);
            if (while_at_the_centre_) {
                while_at_the_centre_();
            }
        }
        ++centre_messages; // after the event, so that who sees the message sees the event done
        const auto cp = sms_core::decode_cp(binary_part(req).value_or(Bytes{}));
        if (!centre_accepts || !cp) {
            return http2::problem_response(403, "Forbidden", "test", "SERVICE_CENTRE_CONGESTION");
        }
        sms_core::RpMessage ack;
        ack.mti = sms_core::RpMti::AckNetworkToMs;
        ack.message_reference = 0x21;
        ack.user_data = sms_core::encode_submit_report_ack(
            sms_core::encode_scts(std::chrono::system_clock::now()));
        std::string type;
        http2::Response resp;
        resp.body = multipart_sms(
            json::object(),
            sms_core::encode_cp(sms_core::make_cp_data_reply(*cp, sms_core::encode_rp(ack))),
            type);
        resp.status = 200;
        resp.headers.emplace("content-type", type);
        return resp;
    }

    std::mutex event_mutex_;
    std::function<void()> while_at_the_centre_;
    std::mutex mutex_;
    std::vector<Bytes> downlink_;
    std::map<std::string, http2::Response> answered_;
    double held_ = 0.0;
    double spent_ = 0.0;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server server_;
    std::vector<std::thread> threads_;
};

class SmsCharging : public ::testing::Test {
protected:
    void start(const std::string& mode, bool continue_on_chf_failure = false) {
        std::ifstream in(SMSF_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["amf_base_url"] = peers.base();
        cfg["udm_registration_enabled"] = false; // no UDM here (ADR-0845)
        cfg["li_poi"]["enabled"] = false;
        cfg["mo_sms"]["iwmsc"] = json{{"enabled", true}, {"base_url", peers.base()}};
        cfg["charging_facts"]["enabled"] = peers.late_is_free.load();
        cfg["sms_charging"]["mode"] = mode;
        cfg["sms_charging"]["continue_on_chf_failure"] = continue_on_chf_failure;
        cfg["sms_charging"]["timeout_ms"] = 1500;
        cfg["sms_charging"]["retry_interval_ms"] = 300;
        cfg["sms_charging"]["retry_later_ms"] = 1000;
        std::filesystem::remove_all(spool);
        cfg["sms_charging"]["spool_dir"] = spool;
        std::ofstream(smsf_config) << cfg.dump(2);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        // The NRF issues namf-* tokens only while an AMF is registered.
        nf_test::register_test_nf("00000000-0000-4000-8000-000000000848", "AMF");
        // What a CHF that a test before killed was at: the CHF of this one would settle it.
        const char* store = std::getenv("CHF_REDIS_URL");
        sw::redis::Redis(store != nullptr ? store : "tcp://127.0.0.1:6379")
            .del("chf:settlement:open");
        start_chf();
        start_smsf();
        nf_test::attach_test_tokens(client);
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto r =
                    client.send(request("PUT",
                                        std::string(kSmsf) + kSupi,
                                        "application/json",
                                        json{{"supi", kSupi},
                                             {"gpsi", "msisdn-99970008480"},
                                             {"amfId", "00000000-0000-4000-8000-000000000848"},
                                             {"accessType", "3GPP_ACCESS"}}
                                            .dump()));
                return r && (r->status == 201 || r->status == 204);
            },
            20s));
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto r = client.send(request("POST", kCharging, "application/json", "{}"));
                return r && r->status == 400;
            },
            20s))
            << "chf never became reachable";
        // Both have their NRF token once an SMS is reserved for; that SMS is not counted, so it
        // must be paid first: the hold is given back before the debit, and PEC does both after the
        // reply.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                const auto before = peers.reservations.load();
                const auto spent_before = peers.spent();
                submit();
                return peers.reservations.load() > before &&
                       nf_test::wait_until_ready(
                           [&] {
                               const auto sms = peers.reservations.load() - before;
                               return std::abs(peers.spent() - spent_before - sms * kOneSms) <
                                          1e-6 &&
                                      std::abs(peers.held()) < 1e-6;
                           },
                           10s);
            },
            30s))
            << "the SMSF never charged";
        spent_at_start = peers.spent();
        messages_at_start = peers.centre_messages;
    }
    void start_chf() {
        ::setenv("CHF_PRODUCT_CATALOG_BASE", peers.base().c_str(), 1);
        ::setenv("CHF_BALANCE_MANAGEMENT_BASE", peers.base().c_str(), 1);
        ::setenv("CHF_SETTLEMENT_RETRY_SECONDS", "1", 1);
        ::setenv("CHF_SMS_SESSION_TIMEOUT_SECONDS", session_timeout.c_str(), 1);
        // As in an installation: its answers do not wait for Doris, which can take longer than the
        // SMSF waits.
        ::setenv("CHF_CDR_BATCH_SIZE", "100", 1);
        chf_.emplace(CHF_PATH);
        ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
        ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
        ::unsetenv("CHF_SETTLEMENT_RETRY_SECONDS");
        ::unsetenv("CHF_SMS_SESSION_TIMEOUT_SECONDS");
        ::unsetenv("CHF_CDR_BATCH_SIZE");
    }
    void start_smsf() {
        ::setenv("SMSF_CONFIG_FILE", smsf_config.c_str(), 1);
        smsf_.emplace(SMSF_PATH);
        ::unsetenv("SMSF_CONFIG_FILE");
        nf_test::wait_tcp_listening(7793);
    }
    // As a crash: SIGKILL.
    static void crash(std::optional<nf_test::SpawnedProcess>& nf) {
        ::kill(nf->pid(), SIGKILL);
        nf->wait_for_exit();
    }
    // An SMS that is under way when `event` happens; nobody waits for its RP reply.
    void submit_and(std::function<void()> event) {
        peers.at_the_centre(std::move(event));
        std::string type;
        auto body = multipart_sms(
            json{{"smsRecordId", "r"}}, sms_data(sms_core::RpMti::DataMsToNetwork), type);
        const auto before = peers.centre_messages.load();
        client.send(request("POST", std::string(kSmsf) + kSupi + "/sendsms", type, body));
        ASSERT_TRUE(
            nf_test::wait_until_ready([&] { return peers.centre_messages.load() > before; }, 10s));
    }
    // The money does not move any more once it is where it should be.
    bool stays(double amount) {
        std::this_thread::sleep_for(2500ms);
        return std::abs(peers.spent() - spent_at_start - amount) < 1e-6 &&
               std::abs(peers.held()) < 1e-6;
    }
    std::size_t spooled() const {
        std::size_t count = 0;
        std::error_code none; // no directory: nothing in it
        for (const auto& file : std::filesystem::directory_iterator(spool, none)) {
            count += file.path().extension() == ".json" ? 1 : 0;
        }
        return count;
    }
    // The CHF settles first and answers then, so the SMSF knows a little later than the balance.
    bool spool_empties() const {
        return nf_test::wait_until_ready([this] { return spooled() == 0; }, 10s);
    }
    static http2::ClientRequest request(const std::string& method,
                                        const std::string& url,
                                        const std::string& type,
                                        std::string body) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        req.headers.emplace("content-type", type);
        req.body = std::move(body);
        return req;
    }
    // One SMS from the phone; returns the RP reply it gets.
    std::optional<sms_core::RpMessage> submit() {
        const auto before = peers.downlink().size();
        std::string type;
        auto body = multipart_sms(
            json{{"smsRecordId", "r"}}, sms_data(sms_core::RpMti::DataMsToNetwork), type);
        const auto r =
            client.send(request("POST", std::string(kSmsf) + kSupi + "/sendsms", type, body));
        if (!r || r->status != 200 ||
            !nf_test::wait_until_ready([&] { return peers.downlink().size() >= before + 2; },
                                       10s)) {
            return std::nullopt;
        }
        const auto cp = sms_core::decode_cp(peers.downlink().at(before + 1));
        const auto rp = cp ? sms_core::decode_rp(cp->rpdu)
                           : tl::expected<sms_core::RpMessage, std::string>(tl::unexpect, "cp");
        return rp ? std::optional(*rp) : std::nullopt;
    }
    // One SMS for the phone, which answers it with RP-ACK or RP-ERROR.
    http2::ClientResponse deliver(bool phone_accepts = true, Bytes tpdu = kDeliver) {
        const auto before = peers.downlink().size();
        std::jthread phone([this, before, phone_accepts](std::stop_token stop) {
            while (!stop.stop_requested() && peers.downlink().size() <= before) {
                std::this_thread::sleep_for(20ms);
            }
            if (stop.stop_requested()) {
                return;
            }
            const auto cp = sms_core::decode_cp(peers.downlink().at(before));
            if (!cp) {
                return;
            }
            sms_core::RpMessage rp;
            rp.mti =
                phone_accepts ? sms_core::RpMti::AckMsToNetwork : sms_core::RpMti::ErrorMsToNetwork;
            rp.message_reference = 0x21;
            if (!phone_accepts) {
                rp.cause = 22; // Memory capacity exceeded
            }
            std::string type;
            auto body =
                multipart_sms(json{{"smsRecordId", "d"}}, from_phone(rp, cp->ti_value, true), type);
            http2::Client own(tls_of("hello-nf"));
            nf_test::attach_test_tokens(own);
            own.send(request("POST", std::string(kSmsf) + kSupi + "/sendsms", type, body));
        });
        std::string type;
        auto body = multipart_sms(
            json::object(), sms_data(sms_core::RpMti::DataNetworkToMs, std::move(tpdu)), type);
        const auto r =
            client.send(request("POST", std::string(kSmsf) + kSupi + "/send-mt-sms", type, body));
        return r ? *r : http2::ClientResponse{};
    }
    // Nothing held any more; the outcome reports are sent by a worker.
    bool settled() {
        return nf_test::wait_until_ready([this] { return std::abs(peers.held()) < 1e-6; }, 10s);
    }
    bool spent_becomes(double amount) {
        return nf_test::wait_until_ready(
                   [&] { return std::abs(peers.spent() - spent_at_start - amount) < 1e-6; }, 10s) &&
               settled();
    }

    Peers peers;
    http2::Client client{tls_of("hello-nf")};
    double spent_at_start = 0.0;
    int messages_at_start = 0;
    std::string session_timeout = "3600";
    const std::string spool = std::string(::testing::TempDir()) + "sms_charging_spool";
    const std::string smsf_config = std::string(::testing::TempDir()) + "sms_charging.json";
    std::optional<nf_test::SpawnedProcess> nrf_, chf_, smsf_;
};

} // namespace

TEST_F(SmsCharging, EcurChargesOnlyWhatIsDelivered) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    auto reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->mti, sms_core::RpMti::AckNetworkToMs);
    EXPECT_TRUE(spent_becomes(kOneSms)) << peers.spent();

    peers.centre_accepts = false;
    reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->cause, 42);
    EXPECT_TRUE(spent_becomes(kOneSms)) << "an SMS the centre refused was charged";

    EXPECT_EQ(deliver().status, 200);
    EXPECT_TRUE(spent_becomes(2 * kOneSms)) << peers.spent();
    EXPECT_EQ(deliver(/*phone_accepts=*/false).status, 200);
    EXPECT_TRUE(spent_becomes(2 * kOneSms)) << "an SMS the phone refused was charged";
    const auto reservations = peers.reservations.load();
    peers.reachable = false;
    EXPECT_EQ(deliver().status, 504);
    EXPECT_EQ(peers.reservations, reservations + 1);
    EXPECT_TRUE(spent_becomes(2 * kOneSms)) << "an SMS for an unreachable phone was charged";
}

// ADR-1013: "Message on time". The receiver pays; the time stamp of kDeliver is long over.
TEST_F(SmsCharging, AnSmsThatComesLateIsFree) {
    peers.late_is_free = true;
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    const auto sent = [](std::chrono::seconds ago) {
        auto tpdu = kDeliver;
        const auto scts = sms_core::encode_scts(std::chrono::system_clock::now() - ago);
        std::ranges::copy(scts, tpdu.begin() + 11);
        return tpdu;
    };
    EXPECT_EQ(deliver(true, sent(5s)).status, 200);
    EXPECT_TRUE(spent_becomes(kOneSms)) << "on time: " << peers.spent();
    EXPECT_EQ(deliver(true, sent(300s)).status, 200);
    EXPECT_TRUE(stays(kOneSms)) << "a late one was charged";
    EXPECT_EQ(deliver(true, sent(5s)).status, 200);
    EXPECT_TRUE(spent_becomes(2 * kOneSms)) << "the next one is on time again";
    EXPECT_EQ(deliver(true, sent(300s)).status, 200);
    EXPECT_EQ(deliver(true, sent(5s)).status, 200);
    EXPECT_TRUE(spent_becomes(3 * kOneSms)) << "one after the other without a pause";
    EXPECT_TRUE(stays(3 * kOneSms));
}

TEST_F(SmsCharging, AnEmptyAccountStopsTheSms) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    peers.credit = peers.spent();
    const auto reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->mti, sms_core::RpMti::ErrorNetworkToMs);
    EXPECT_EQ(reply->cause, 50);
    EXPECT_EQ(peers.centre_messages, messages_at_start) << "a refused SMS reached the centre";
    const auto downlink = peers.downlink().size();
    const auto mt = deliver();
    EXPECT_EQ(mt.status, 403);
    EXPECT_EQ(json::parse(mt.body).at("cause"), "SERVICE_NOT_ALLOWED");
    EXPECT_EQ(peers.downlink().size(), downlink) << "a refused SMS reached the phone";

    // One SMS is covered although the price is for 100.
    peers.credit = peers.spent() + kOneSms;
    ASSERT_TRUE(submit());
    EXPECT_TRUE(spent_becomes(kOneSms));

    peers.balance_up = false; // no verdict: a network failure, not an empty account
    const auto down = submit();
    ASSERT_TRUE(down);
    EXPECT_EQ(down->cause, 38);
}

TEST_F(SmsCharging, ThePolicyCanCarrySmsWithoutAVerdict) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR", /*continue_on_chf_failure=*/true));
    peers.balance_up = false;
    const auto reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->mti, sms_core::RpMti::AckNetworkToMs);
}

TEST_F(SmsCharging, IecChargesAtSubmission) {
    ASSERT_NO_FATAL_FAILURE(start("IEC"));
    peers.centre_accepts = false;
    ASSERT_TRUE(submit());
    EXPECT_TRUE(spent_becomes(kOneSms)) << peers.spent();
    peers.credit = peers.spent();
    const auto reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->cause, 50);
    EXPECT_TRUE(spent_becomes(kOneSms));
}

TEST_F(SmsCharging, PecChargesAfterDeliveryAndNeverRefuses) {
    ASSERT_NO_FATAL_FAILURE(start("PEC"));
    ASSERT_TRUE(submit());
    EXPECT_TRUE(spent_becomes(kOneSms)) << peers.spent();
    peers.centre_accepts = false;
    ASSERT_TRUE(submit());
    EXPECT_FALSE(nf_test::wait_until_ready(
        [this] { return peers.spent() - spent_at_start > kOneSms + 1e-6; }, 2s))
        << "a failed SMS was charged";
    peers.centre_accepts = true;
    peers.credit = peers.spent();
    const auto reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->mti, sms_core::RpMti::AckNetworkToMs);
}

TEST(SmsChargingInformation, CarriesWhatTheSmsShows) {
    smsf::ChargedSms sms;
    sms.supi = kSupi;
    sms.gpsi = "msisdn-99970008480";
    sms.service_centre = {0x91, 0x99, 0x79, 0x00, 0x00, 0x00, 0xF0};
    sms.message_reference = 7;
    sms.data_coding_scheme = smsf::data_coding_scheme_of(kSubmit, true);
    std::size_t used = 0;
    sms.other_party = *sms_core::decode_tp_address(std::span(kSubmit).subspan(2), used);
    const auto mo = smsf::sms_charging_information(sms, std::nullopt);
    EXPECT_EQ(mo,
              (json{{"originatorInfo",
                     {{"originatorGPSI", "msisdn-99970008480"},
                      {"sMOriginatorInterface", {{"interfaceType", "MOBILE_ORIGINATING"}}}}},
                    {"recipientInfo", json::array({{{"recipientGPSI", "msisdn-46708251358"}}})},
                    {"sMSCAddress", "99970000000"},
                    {"sMDataCodingScheme", 0},
                    {"sMMessageType", "SUBMISSION"},
                    {"messageReference", "7"}}));

    sms.mobile_originated = false;
    sms.message_reference.reset();
    sms.data_coding_scheme =
        smsf::data_coding_scheme_of(Bytes{0x04, 0x03, 0x81, 0x21, 0xF3, 0x00, 0x08}, false);
    EXPECT_EQ(sms.data_coding_scheme, 8);
    sms.other_party = sms_core::TpAddress{.type_of_address = 0x81, .digits = "123", .raw = {}};
    const auto mt = smsf::sms_charging_information(sms, 27);
    EXPECT_EQ(mt.at("originatorInfo").at("originatorOtherAddress"),
              (json{{"sMaddressType", "OTHER"}, {"sMaddressData", "123"}}));
    EXPECT_EQ(mt.at("recipientInfo").at(0).at("recipientGPSI"), "msisdn-99970008480");
    EXPECT_EQ(mt.at("sMSresult"), 27);
    EXPECT_FALSE(smsf::data_coding_scheme_of(Bytes{0x11, 0x00, 0x0B}, true));
}

TEST(OneTimeEvent, KindAndUnits) {
    const auto parse = [](json extra) {
        json j{{"nfConsumerIdentification", {{"nodeFunctionality", "SMSF"}}},
               {"invocationTimeStamp", "2026-12-23T00:00:00Z"},
               {"invocationSequenceNumber", 1}};
        j.update(extra);
        return j.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>();
    };
    EXPECT_EQ(chf::event_kind(parse(json::object())), chf::EventKind::None);
    EXPECT_EQ(chf::event_kind(parse({{"oneTimeEvent", true}})), chf::EventKind::Iec);
    EXPECT_EQ(chf::event_kind(parse({{"oneTimeEvent", true}, {"oneTimeEventType", "PEC"}})),
              chf::EventKind::Pec);
    EXPECT_FALSE(chf::event_kind(parse({{"oneTimeEvent", true}, {"oneTimeEventType", "XYZ"}})));

    auto data = parse({{"pDUSessionChargingInformation", json::object()}});
    EXPECT_FALSE(chf::add_single_sms_usage(data, 5, chf::SmsPhase::Event));
    auto pack = parse(
        {{"sMSChargingInformation", json::object()},
         {"multipleUnitUsage",
          json::array({{{"ratingGroup", 9}, {"requestedUnit", {{"serviceSpecificUnits", 3}}}}})}});
    EXPECT_FALSE(chf::add_single_sms_usage(pack, 5, chf::SmsPhase::Event));
    EXPECT_EQ(chf::event_service_units(pack.multipleUnitUsage->front()), 3);
    auto failed = parse({{"sMSChargingInformation", {{"sMSresult", 27}}}});
    ASSERT_TRUE(chf::add_single_sms_usage(failed, 5, chf::SmsPhase::Termination));
    EXPECT_EQ(failed.multipleUnitUsage->front().ratingGroup, 5);
    EXPECT_EQ(chf::event_service_units(failed.multipleUnitUsage->front()), 0);
}

// ADR-0862, the failures around an SMS. Each ends with nothing held and the right amount paid once.

// The CHF reserved, but its answer came too late: the sender got an error, so nothing is paid.
TEST_F(SmsCharging, ALostInitialAnswerLeavesNothingHeld) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    const auto reservations = peers.reservations.load();
    peers.balance_delay = 2500ms; // the SMSF waits 1.5 s
    const auto reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->mti, sms_core::RpMti::ErrorNetworkToMs);
    peers.balance_delay = 0ms;
    // Counted, not looked at: the CHF gives the hold back within milliseconds.
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return peers.reservations.load() > reservations; }, 5s))
        << "the CHF never held anything: the test shows nothing";
    EXPECT_TRUE(spent_becomes(0.0)) << "held: " << peers.held();
    EXPECT_TRUE(stays(0.0));
    EXPECT_TRUE(spool_empties());
}

// ADR-0880: the balance is so slow that the SMSF asks again, more than once, while the CHF still
// works on the first request. The money is held once, not once for each time.
TEST_F(SmsCharging, ARequestThatComesAgainWhileItIsWorkedOnHoldsTheMoneyOnce) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    const auto reservations = peers.reservations.load();
    peers.balance_delay = 6000ms; // the CHF makes a repeat wait 2 s
    const auto reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->mti, sms_core::RpMti::ErrorNetworkToMs);
    peers.balance_delay = 0ms;
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return peers.reservations.load() > reservations; }, 10s));
    EXPECT_TRUE(spent_becomes(0.0)) << "held: " << peers.held();
    EXPECT_TRUE(stays(0.0));
    EXPECT_EQ(peers.reservations.load(), reservations + 1);
    EXPECT_TRUE(spool_empties());
}

// The CHF dies while the SMS is delivered, then the SMSF too. Both come back: the SMS is paid once.
TEST_F(SmsCharging, AnOutcomeSurvivesTheDeathOfTheChfAndTheSmsf) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    ASSERT_NO_FATAL_FAILURE(submit_and([this] { crash(chf_); }));
    std::this_thread::sleep_for(2500ms); // past all quick attempts
    EXPECT_NEAR(peers.held(), kOneSms, 1e-6);
    EXPECT_EQ(spooled(), 1u);
    crash(smsf_);
    peers.at_the_centre(nullptr);
    start_chf();
    start_smsf();
    EXPECT_TRUE(nf_test::wait_until_ready(
        [this] { return std::abs(peers.spent() - spent_at_start - kOneSms) < 1e-6; }, 20s))
        << peers.spent();
    EXPECT_TRUE(stays(kOneSms));
    EXPECT_TRUE(spool_empties());
}

// The SMSF dies with the SMS on its way: it does not know the outcome, so the SMS is not paid.
TEST_F(SmsCharging, AnSmsfThatDiesBeforeTheOutcomeGivesTheMoneyBack) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    ASSERT_NO_FATAL_FAILURE(submit_and([this] { crash(smsf_); }));
    EXPECT_NEAR(peers.held(), kOneSms, 1e-6);
    peers.at_the_centre(nullptr);
    start_smsf();
    EXPECT_TRUE(spent_becomes(0.0)) << "held: " << peers.held();
    EXPECT_TRUE(stays(0.0));
}

// The same, and the SMSF never comes back: the CHF ends the session by itself.
TEST_F(SmsCharging, TheChfEndsAnSmsSessionWithoutAnOutcome) {
    session_timeout = "4";
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    ASSERT_NO_FATAL_FAILURE(submit_and([this] { crash(smsf_); }));
    EXPECT_NEAR(peers.held(), kOneSms, 1e-6);
    EXPECT_TRUE(spent_becomes(0.0)) << "held: " << peers.held();
}

// The balance system is away when the outcome comes, and the CHF dies with the settlement open.
TEST_F(SmsCharging, ASettlementSurvivesABalanceOutageAndTheDeathOfTheChf) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    ASSERT_NO_FATAL_FAILURE(submit_and([this] { peers.balance_up = false; }));
    std::this_thread::sleep_for(1500ms);
    EXPECT_NEAR(peers.held(), kOneSms, 1e-6);
    crash(chf_);
    peers.balance_up = true;
    start_chf();
    EXPECT_TRUE(nf_test::wait_until_ready(
        [this] { return std::abs(peers.spent() - spent_at_start - kOneSms) < 1e-6; }, 20s))
        << peers.spent();
    EXPECT_TRUE(stays(kOneSms));
}

// The balance did it, but its answers were lost: repeated, and paid once.
TEST_F(SmsCharging, LostAnswersOfTheBalanceDoNotChargeTwice) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    // Of the unreserve, then of the debit; the reservation is through by then.
    peers.at_the_centre([this] { peers.balance_answers_to_lose = 2; });
    ASSERT_TRUE(submit());
    EXPECT_TRUE(
        nf_test::wait_until_ready([this] { return peers.balance_answers_to_lose == 0; }, 10s));
    EXPECT_TRUE(spent_becomes(kOneSms)) << peers.spent();
    EXPECT_TRUE(stays(kOneSms));
}

// The balance reserved, but its answer was lost: the SMS is refused, and nothing stays held.
TEST_F(SmsCharging, ALostAnswerToTheReservationLeavesNothingHeld) {
    ASSERT_NO_FATAL_FAILURE(start("ECUR"));
    const auto reservations = peers.reservations.load();
    peers.balance_answers_to_lose = 1;
    const auto reply = submit();
    ASSERT_TRUE(reply);
    EXPECT_EQ(reply->mti, sms_core::RpMti::ErrorNetworkToMs);
    EXPECT_GT(peers.reservations.load(), reservations)
        << "nothing was held: the test shows nothing";
    EXPECT_TRUE(spent_becomes(0.0)) << "held: " << peers.held();
    EXPECT_TRUE(stays(0.0));
}
