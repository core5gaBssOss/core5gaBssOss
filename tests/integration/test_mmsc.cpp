// ADR-0926: the MMSC and MMS charging on N100 (TS 32.270 clause 5.4), through the real nrf, mmsc
// and chf. The phones speak MM1 from addresses of their own on the loopback network. The BSF, the
// UDM, the product catalogue and the balance management are scripted here; the balance keeps what
// is held and what is spent, so each test ends on the money. The price is 5.00 for 100 messages:
// 0.05 each.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/json_body.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <pqxx/pqxx>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "charging.hpp"
#include "pdu.hpp"
#include "scripted_bss.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using mmsc::Bytes;
using mmsc::FieldName;
using mmsc::MessageType;
using mmsc::Pdu;
using mmsc::ResponseStatus;
using mmsc::RetrieveStatus;
using nlohmann::json;
namespace http2 = sbi_core::http2;
namespace beast_http = boost::beast::http;

Bytes operator+(Bytes a, const std::string& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

const std::string kZero(1, '\0');

// Octet by octet from MMS_ENC chapter 7, not made by the code under test.
const Bytes kSubmission = Bytes{0x8C, 0x80, 0x98} + "T1" + kZero + // m-send-req, transaction T1
                          std::string("\x8D\x93", 2) +             // version 1.3
                          std::string("\x89\x01\x81", 3) +         // From: insert the address
                          std::string("\x97") + "+99970000102/TYPE=PLMN" + kZero + // To
                          std::string("\x96\x07\xEA", 3) + "Gr\xC3\xBC\x65" +
                          kZero +                                      // Subject in UTF-8 (106)
                          std::string("\x88\x04\x81\x02\x0E\x10", 6) + // expires in 3600 s
                          std::string("\x8F\x82", 2) +                 // high priority
                          std::string("\x86\x80", 2) +                 // delivery report, please
                          std::string("\x84\x9E", 2) +                 // Content-Type: image/jpeg
                          "JPEG" + kZero + "data";

TEST(MmscPdu, ReadsASubmission) {
    const auto pdu = Pdu::decode(kSubmission);
    ASSERT_TRUE(pdu);
    EXPECT_EQ(pdu->type(), 128);
    EXPECT_EQ(pdu->version_major(), 1);
    EXPECT_EQ(pdu->text(FieldName::kTransactionId), "T1");
    EXPECT_EQ(pdu->from(), "") << "the network inserts it";
    EXPECT_EQ(pdu->strings(FieldName::kTo), std::vector<std::string>{"+99970000102/TYPE=PLMN"});
    EXPECT_EQ(pdu->string(FieldName::kSubject), "Gr\xC3\xBC\x65");
    EXPECT_EQ(pdu->time(FieldName::kExpiry, 1000), 4600U);
    EXPECT_EQ(pdu->octet(FieldName::kPriority), 130);
    EXPECT_EQ(pdu->content_type(), "image/jpeg");
    EXPECT_EQ(pdu->content(), Bytes{} + "JPEG" + kZero + "data");
    EXPECT_EQ(pdu->encode(), kSubmission) << "nothing is lost or changed";
}

TEST(MmscPdu, WritesAnAnswer) {
    Pdu pdu(MessageType::kSendConf);
    pdu.set_octet(FieldName::kResponseStatus, ResponseStatus::kOk)
        .set_text(FieldName::kMessageId, "m@x")
        .set_text(FieldName::kTransactionId, "T1");
    EXPECT_EQ(pdu.encode(),
              (Bytes{0x8C, 0x81, 0x98} + "T1" + kZero + std::string("\x8D\x93\x92\x80\x8B", 5) +
               "m@x" + kZero))
        << "type, transaction and version come first";
}

TEST(MmscPdu, LongAndForeignValuesComeBackAsTheyWere) {
    const std::string subject = "\xC3\x84" + std::string(300, 'x');
    Pdu pdu(MessageType::kRetrieveConf);
    pdu.set_string(FieldName::kSubject, subject)
        .set_from("+1/TYPE=PLMN")
        .set_long_integer(FieldName::kDate, 1798761600)
        .set_relative_time(FieldName::kExpiry, 60);
    const auto back = Pdu::decode(pdu.encode());
    ASSERT_TRUE(back);
    EXPECT_EQ(back->string(FieldName::kSubject), subject);
    EXPECT_EQ(back->from(), "+1/TYPE=PLMN");
    EXPECT_EQ(back->long_integer(FieldName::kDate), 1798761600U);
    EXPECT_EQ(back->time(FieldName::kExpiry, UINT64_MAX - 5), UINT64_MAX) << "no overflow";

    // An end-of-string in a value must not start a field of its own.
    Pdu tricky(MessageType::kSendConf);
    tricky.set_text(FieldName::kTransactionId, "T" + kZero + "\x92\x80");
    EXPECT_FALSE(Pdu::decode(tricky.encode())->has(FieldName::kResponseStatus));
}

TEST(MmscPdu, WhatIsCutOrBrokenIsRefusedOrReadWithinItsBounds) {
    const auto touch = [](const Bytes& octets) {
        if (const auto pdu = Pdu::decode(octets)) {
            for (int name = 1; name < 0x40; ++name) {
                const auto field = static_cast<FieldName>(name);
                pdu->octet(field);
                pdu->text(field);
                pdu->long_integer(field);
                pdu->string(field);
                pdu->strings(field);
                pdu->time(field, 1);
            }
            pdu->from();
            pdu->content_type();
            pdu->encode();
        }
    };
    for (std::size_t size = 0; size <= kSubmission.size(); ++size) {
        touch(Bytes(kSubmission.begin(), kSubmission.begin() + static_cast<std::ptrdiff_t>(size)));
    }
    std::mt19937 random(926);
    for (int round = 0; round < 20000; ++round) {
        auto octets = kSubmission;
        for (int i = 0; i < 3; ++i) {
            octets[random() % octets.size()] = static_cast<std::uint8_t>(random());
        }
        touch(octets);
    }
    EXPECT_FALSE(Pdu::decode({}));
    EXPECT_FALSE(Pdu::decode({0x98, 'T', 0})) << "the message type is not first";
}

TEST(MmscPdu, OnlyPhoneNumbersArePhoneNumbers) {
    EXPECT_EQ(mmsc::phone_number("+999-700.001/TYPE=PLMN"), "+999700001");
    EXPECT_EQ(mmsc::phone_number("0401234567/TYPE=PLMN"), "0401234567");
    for (const char* other : {"joe@user.org",
                              "12345",
                              "195.153.199.30/TYPE=IPv4",
                              "+/TYPE=PLMN",
                              "1+2/TYPE=PLMN",
                              "/TYPE=PLMN"}) {
        EXPECT_FALSE(mmsc::phone_number(other)) << other;
    }
}

// The generated type accepts it, and it says what TS 32.270 table 6.4.2.1 asks for.
TEST(MmscCharging, SaysWhoSentWhatToWhom) {
    mmsc::Message message{.id = "m@x",
                          .originator = {"imsi-1", "msisdn-1"},
                          .recipients = {{"imsi-2", "msisdn-2"}, {"imsi-3", "msisdn-3"}},
                          .submission = *Pdu::decode(kSubmission),
                          .submitted_at = {},
                          .available_at = {},
                          .expires_at = {}};
    const auto checked = [](json part) {
        part["nfConsumerIdentification"] = {{"nodeFunctionality", "MMS_Node"}};
        part["invocationTimeStamp"] = "2026-12-27T00:00:00Z";
        part["invocationSequenceNumber"] = 1;
        return json(part.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>());
    };
    const auto sent = checked(mmsc::submission_charging(message, 6));
    const auto& info = sent.at("mMSChargingInformation");
    EXPECT_EQ(info.at("messageType"), "submission");
    EXPECT_EQ(info.at("mmOriginatorInfo"), (json{{"originatorGPSI", "msisdn-1"}}))
        << "its SUPI is the subscriber identifier already";
    EXPECT_EQ(info.at("mmRecipientInfoList").at(1),
              (json{{"recipientSUPI", "imsi-3"}, {"recipientGPSI", "msisdn-3"}}));
    EXPECT_EQ(info.at("mmPriority"), "HIGH");
    EXPECT_EQ(info.at("messageSize"), 9);
    EXPECT_EQ(info.at("mmContentType"), (json{{"addtypeInfo", "image/jpeg"}, {"contentSize", 9}}));
    EXPECT_EQ(info.at("deliveryReportRequested"), true);
    EXPECT_FALSE(info.contains("readReplyReportRequested")) << "not said by the phone";
    EXPECT_EQ(
        sent.at("multipleUnitUsage").at(0).at("usedUnitContainer").at(0).at("serviceSpecificUnits"),
        2);

    const auto fetched =
        checked(mmsc::retrieval_charging(message, message.recipients[0], 6, mmsc::Delivery::Asked));
    EXPECT_EQ(fetched.at("mMSChargingInformation").at("mmOriginatorInfo").at("originatorSUPI"),
              "imsi-1");
    EXPECT_EQ(fetched.at("mMSChargingInformation").at("mmRecipientInfoList"),
              json::array({{{"recipientGPSI", "msisdn-2"}}}));
    EXPECT_EQ(fetched.at("multipleUnitUsage").at(0).at("requestedUnit").at("serviceSpecificUnits"),
              1);
    const auto lost = checked(
        mmsc::retrieval_charging(message, message.recipients[0], 6, mmsc::Delivery::NotDone));
    EXPECT_EQ(
        lost.at("multipleUnitUsage").at(0).at("usedUnitContainer").at(0).at("serviceSpecificUnits"),
        0);
}

constexpr double kOne = 0.05;
// The last number of a phone's address and of its SUPI and number.
constexpr int kAnna = 101;
constexpr int kBen = 102;
constexpr int kCleo = 103;
constexpr int kNobody = 109;

std::string address_of(int phone) {
    return "127.0.0." + std::to_string(phone);
}
std::string supi_of(int phone) {
    return "imsi-999700000926" + std::to_string(phone);
}
std::string number_of(int phone) {
    return "99970000" + std::to_string(phone);
}

http2::TlsConfig tls_of(const char* nf) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class Peers {
public:
    Peers() : server_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        server_.add_route(
            "GET", "/nbsf-management/v1/pcfBindings", [this](const http2::Request& req) {
                if (!directory_up) {
                    return http2::Response::json(503, "{}");
                }
                const auto asked = req.query_params.find("ipv4Addr");
                for (const int phone : {kAnna, kBen, kCleo}) {
                    if (asked != req.query_params.end() && asked->second == address_of(phone)) {
                        json binding{{"supi", supi_of(phone)},
                                     {"ipv4Addr", address_of(phone)},
                                     {"dnn", "internet"},
                                     {"snssai", {{"sst", 1}}}};
                        if (phone != kBen) { // his number is asked for at the UDM
                            binding["gpsi"] = "msisdn-" + number_of(phone);
                        }
                        return http2::Response::json(200, binding.dump());
                    }
                }
                http2::Response none;
                none.status = 204;
                return none;
            });
        server_.add_route(
            "GET", "/nudm-sdm/v2/{ueId}/id-translation-result", [this](const http2::Request& req) {
                if (!directory_up) {
                    return http2::Response::json(503, "{}");
                }
                const auto id = req.path_params.at("ueId");
                for (const int phone : {kAnna, kBen, kCleo}) {
                    if (id == supi_of(phone) || id == "msisdn-" + number_of(phone)) {
                        return http2::Response::json(
                            200,
                            json{{"supi", supi_of(phone)}, {"gpsi", "msisdn-" + number_of(phone)}}
                                .dump());
                    }
                }
                return http2::problem_response(404, "Not Found", "no such user", "USER_NOT_FOUND");
            });
        bss.add_routes(server_);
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
    double held() { return bss.held(); }
    double spent() { return bss.spent(); }

    std::atomic<bool> directory_up{true};
    nf_test::ScriptedBss bss{6, 0.05};
    std::atomic<double>& credit = bss.credit;

private:
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Server server_;
    std::vector<std::thread> threads_;
};

std::string database_url() {
    if (const char* env = std::getenv("MMSC_DATABASE_URL"); env != nullptr && *env != '\0') {
        return env;
    }
    std::ifstream in(MMSC_CONFIG_TEMPLATE);
    return json::parse(in).at("database_url").get<std::string>();
}

class Mmsc : public ::testing::Test {
protected:
    struct Reply {
        int status = 0; // of HTTP; 0: no answer
        std::optional<Pdu> pdu;
        std::uint8_t result() const { // X-Mms-Response-Status or X-Mms-Retrieve-Status
            const auto sent = pdu ? pdu->octet(FieldName::kResponseStatus) : std::nullopt;
            const auto got = pdu ? pdu->octet(FieldName::kRetrieveStatus) : std::nullopt;
            return sent.value_or(got.value_or(0));
        }
    };

    void SetUp() override {
        try {
            pqxx::connection c(database_url());
            pqxx::work txn(c);
            txn.exec("DROP TABLE IF EXISTS mm_recipient, mm_message");
            txn.commit();
        } catch (const std::exception&) {
            GTEST_SKIP() << "no MMSC PostgreSQL at " << database_url();
        }
    }
    void start(const std::string& mode = "ECUR", int acknowledge_seconds = 60) {
        std::ifstream in(MMSC_CONFIG_TEMPLATE);
        json cfg = json::parse(in);
        cfg["bsf_base_url"] = peers.base();
        cfg["udm_base_url"] = peers.base();
        cfg["database_url"] = database_url();
        cfg["acknowledge_seconds"] = acknowledge_seconds;
        cfg["max_content_octets"] = 2000;
        cfg["mms_charging"]["retrieval_mode"] = mode;
        cfg["mms_charging"]["spool_dir"] = spool;
        std::filesystem::remove_all(spool);
        std::ofstream(config) << cfg.dump(2);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        ::setenv("CHF_PRODUCT_CATALOG_BASE", peers.base().c_str(), 1);
        ::setenv("CHF_BALANCE_MANAGEMENT_BASE", peers.base().c_str(), 1);
        chf_.emplace(CHF_PATH);
        ::unsetenv("CHF_PRODUCT_CATALOG_BASE");
        ::unsetenv("CHF_BALANCE_MANAGEMENT_BASE");
        start_mmsc();
        // Both have their NRF token once a message is charged.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] { return send(kAnna, {kBen}).result() == ResponseStatus::kOk; }, 40s));
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] { return peers.spent() > 0.0 && std::abs(peers.held()) < 1e-6; }, 10s));
        std::this_thread::sleep_for(300ms);
        spent_at_start = peers.spent();
    }
    void start_mmsc() {
        ::setenv("MMSC_CONFIG_FILE", config.c_str(), 1);
        mmsc_.emplace(MMSC_PATH);
        ::unsetenv("MMSC_CONFIG_FILE");
        nf_test::wait_tcp_listening(7844);
    }

    // HTTP/1.1 from the address of that phone.
    static Reply exchange(int phone,
                          beast_http::verb method,
                          const std::string& target,
                          const Bytes& body = {},
                          const std::string& type = "application/vnd.wap.mms-message") {
        namespace asio = boost::asio;
        Reply out;
        try {
            asio::io_context ioc;
            asio::ip::tcp::socket socket(ioc, asio::ip::tcp::v4());
            socket.bind({asio::ip::make_address(address_of(phone)), 0});
            socket.connect({asio::ip::make_address("127.0.0.1"), 7844});
            beast_http::request<beast_http::vector_body<std::uint8_t>> req{method, target, 11};
            req.set(beast_http::field::host, "mmsc");
            if (!body.empty()) {
                req.set(beast_http::field::content_type, type);
            }
            req.body() = body;
            req.prepare_payload();
            beast_http::write(socket, req);
            boost::beast::flat_buffer buffer;
            beast_http::response<beast_http::vector_body<std::uint8_t>> resp;
            beast_http::read(socket, buffer, resp);
            out.status = static_cast<int>(resp.result_int());
            out.pdu = Pdu::decode(resp.body());
        } catch (const std::exception&) {
        }
        return out;
    }
    Pdu submission(const std::vector<int>& to) {
        Pdu pdu(MessageType::kSendReq);
        pdu.set_text(FieldName::kTransactionId, run_ + std::to_string(++transactions_));
        pdu.set_from("+1234/TYPE=PLMN"); // a phone cannot name itself
        for (std::size_t i = 0; i < to.size(); ++i) {
            static constexpr FieldName kKinds[] = {FieldName::kTo, FieldName::kCc, FieldName::kBcc};
            pdu.set_string(kKinds[i], "+" + number_of(to[i]) + "/TYPE=PLMN");
        }
        pdu.set_content_of(*Pdu::decode(kSubmission));
        return pdu;
    }
    static Reply post(int phone, const Pdu& pdu) {
        return exchange(phone, beast_http::verb::post, "/", pdu.encode());
    }
    Reply send(int from, const std::vector<int>& to) { return post(from, submission(to)); }
    static std::string id_of(const Reply& reply) {
        return reply.pdu ? reply.pdu->text(FieldName::kMessageId).value_or("") : "";
    }
    static Reply fetch(int phone, const std::string& id) {
        return exchange(phone, beast_http::verb::get, "/" + id);
    }
    static Reply acknowledge(int phone, const Reply& retrieved) {
        Pdu pdu(MessageType::kAcknowledgeInd);
        pdu.set_text(FieldName::kTransactionId,
                     retrieved.pdu->text(FieldName::kTransactionId).value_or("none"));
        return post(phone, pdu);
    }

    // The balance gets there, with nothing held, and stays.
    bool settles_at(double messages) {
        const auto there = [&] {
            return std::abs(peers.spent() - spent_at_start - messages * kOne) < 1e-6 &&
                   std::abs(peers.held()) < 1e-6;
        };
        if (!nf_test::wait_until_ready(there, 10s)) {
            ADD_FAILURE() << "spent " << peers.spent() - spent_at_start << ", held "
                          << peers.held();
            return false;
        }
        std::this_thread::sleep_for(500ms);
        return there();
    }

    Peers peers;
    double spent_at_start = 0.0;
    int transactions_ = 0;
    // The CHF remembers a submission for an hour, longer than a test.
    const std::string run_ =
        "T" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "-";
    const std::string spool = std::string(::testing::TempDir()) + "mmsc_charging_spool";
    const std::string config = std::string(::testing::TempDir()) + "mmsc.json";
    std::optional<nf_test::SpawnedProcess> nrf_, chf_, mmsc_;
};

TEST_F(Mmsc, SendingAndFetchingAreChargedOnceEach) {
    start();
    const auto pdu = submission({kBen});
    const auto sent = post(kAnna, pdu);
    ASSERT_EQ(sent.result(), ResponseStatus::kOk);
    EXPECT_TRUE(settles_at(1));
    // The answer was lost, says the phone.
    EXPECT_EQ(id_of(post(kAnna, pdu)), id_of(sent));
    EXPECT_TRUE(settles_at(1));

    const auto got = fetch(kBen, id_of(sent));
    ASSERT_EQ(got.result(), RetrieveStatus::kOk);
    EXPECT_EQ(got.pdu->content(), pdu.content());
    EXPECT_EQ(got.pdu->content_type(), "image/jpeg");
    EXPECT_EQ(got.pdu->from(), "+" + number_of(kAnna) + "/TYPE=PLMN");
    EXPECT_NEAR(peers.held(), kOne, 1e-6) << "held until the phone has it";
    const auto again = fetch(kBen, id_of(sent));
    EXPECT_EQ(again.pdu->text(FieldName::kTransactionId), got.pdu->text(FieldName::kTransactionId));
    EXPECT_NEAR(peers.held(), kOne, 1e-6) << "still the one";

    EXPECT_EQ(acknowledge(kAnna, got).status, 200) << "not hers: it changes nothing";
    EXPECT_NEAR(peers.held(), kOne, 1e-6);
    EXPECT_EQ(acknowledge(kBen, got).status, 200);
    EXPECT_TRUE(settles_at(2));
    EXPECT_EQ(fetch(kBen, id_of(sent)).result(), RetrieveStatus::kMessageNotFound);
}

TEST_F(Mmsc, AnEmptyAccountNeitherSendsNorFetches) {
    start();
    const auto waiting = id_of(send(kAnna, {kBen}));
    ASSERT_TRUE(settles_at(1));
    peers.credit = 0.0;
    const auto sent = send(kAnna, {kBen});
    EXPECT_EQ(sent.result(), ResponseStatus::kLackOfPrepaid);
    EXPECT_EQ(id_of(sent), "");
    const auto got = fetch(kBen, waiting);
    EXPECT_EQ(got.result(), RetrieveStatus::kServiceDenied);
    EXPECT_TRUE(got.pdu->content().empty());
    EXPECT_TRUE(settles_at(1));
    peers.credit = 10.0;
    EXPECT_EQ(fetch(kBen, waiting).result(), RetrieveStatus::kOk);
}

TEST_F(Mmsc, EachRecipientIsPaidForAndOnlyTheyCanFetch) {
    start();
    const auto sent = send(kAnna, {kBen, kCleo, kAnna});
    EXPECT_TRUE(settles_at(3));
    const auto got = fetch(kCleo, id_of(sent));
    ASSERT_EQ(got.result(), RetrieveStatus::kOk);
    EXPECT_TRUE(got.pdu->has(FieldName::kCc));
    EXPECT_FALSE(got.pdu->has(FieldName::kBcc)) << "nobody is told of it";
    acknowledge(kCleo, got);
    EXPECT_TRUE(settles_at(4));

    const auto for_ben = id_of(send(kAnna, {kBen}));
    EXPECT_EQ(fetch(kCleo, for_ben).result(), RetrieveStatus::kMessageNotFound);
    EXPECT_EQ(fetch(kNobody, for_ben).result(), RetrieveStatus::kServiceDenied);
    EXPECT_EQ(send(kNobody, {kBen}).result(), ResponseStatus::kServiceDenied);
    EXPECT_TRUE(settles_at(5));
}

TEST_F(Mmsc, WhatIsNeverAcknowledgedIsChargedOnce) {
    start("ECUR", 1);
    const auto id = id_of(send(kAnna, {kBen}));
    ASSERT_EQ(fetch(kBen, id).result(), RetrieveStatus::kOk);
    EXPECT_TRUE(settles_at(2));
    // Paid for: it can be fetched again and costs nothing more.
    const auto again = fetch(kBen, id);
    EXPECT_EQ(again.result(), RetrieveStatus::kOk);
    EXPECT_FALSE(again.pdu->content().empty());
    std::this_thread::sleep_for(2500ms);
    EXPECT_TRUE(settles_at(2));
}

TEST_F(Mmsc, AnMmscThatDiesGivesTheMoneyBack) {
    start();
    const auto id = id_of(send(kAnna, {kBen}));
    ASSERT_EQ(fetch(kBen, id).result(), RetrieveStatus::kOk);
    EXPECT_NEAR(peers.held(), kOne, 1e-6);
    ::kill(mmsc_->pid(), SIGKILL);
    mmsc_->wait_for_exit();
    start_mmsc();
    EXPECT_TRUE(settles_at(1)) << "it does not know whether the phone has the message";
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto got = fetch(kBen, id);
            return got.result() == RetrieveStatus::kOk && acknowledge(kBen, got).status == 200;
        },
        20s));
    EXPECT_TRUE(settles_at(2));
}

TEST_F(Mmsc, FetchingCanBeChargedBeforeOrAfterwards) {
    start("IEC");
    auto id = id_of(send(kAnna, {kBen}));
    auto got = fetch(kBen, id);
    EXPECT_TRUE(settles_at(2)) << "before it is acknowledged";
    acknowledge(kBen, got);
    EXPECT_TRUE(settles_at(2));

    mmsc_.reset();
    std::ifstream in(config);
    auto cfg = json::parse(in);
    cfg["mms_charging"]["retrieval_mode"] = "PEC";
    std::ofstream(config) << cfg.dump(2);
    start_mmsc();
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            id = id_of(send(kAnna, {kBen}));
            return !id.empty();
        },
        20s));
    ASSERT_TRUE(settles_at(3));
    got = fetch(kBen, id);
    ASSERT_EQ(got.result(), RetrieveStatus::kOk);
    EXPECT_TRUE(settles_at(3)) << "only once the phone has it";
    acknowledge(kBen, got);
    EXPECT_TRUE(settles_at(4));
}

TEST_F(Mmsc, WhatItCannotCarryIsRefusedAndCostsNothing) {
    start();
    const auto refused = [&](const std::function<void(Pdu&)>& change) {
        auto pdu = submission({kBen});
        change(pdu);
        return post(kAnna, pdu).result();
    };
    EXPECT_EQ(refused([](Pdu& p) { p.set_string(FieldName::kTo, "joe@user.org"); }),
              ResponseStatus::kAddressUnresolved);
    EXPECT_EQ(refused([](Pdu& p) { p.set_string(FieldName::kTo, "+99970000109/TYPE=PLMN"); }),
              ResponseStatus::kAddressUnresolved);
    EXPECT_EQ(refused([](Pdu& p) { p.remove(FieldName::kTo); }), ResponseStatus::kFormatCorrupt);
    EXPECT_EQ(refused([](Pdu& p) { p.set_octet(FieldName::kMmsVersion, 0xA0); }),
              ResponseStatus::kUnsupportedMessage);
    EXPECT_EQ(refused([](Pdu& p) { p.set_octet(FieldName::kReplyCharging, 128); }),
              ResponseStatus::kReplyChargingNotSupported);
    EXPECT_EQ(refused([](Pdu& p) { p.set_relative_time(FieldName::kExpiry, 0); }),
              ResponseStatus::kFormatCorrupt);
    EXPECT_EQ(refused([](Pdu& p) {
                  auto large = kSubmission;
                  large.resize(large.size() + 3000, 'x');
                  p.set_content_of(*Pdu::decode(large));
              }),
              ResponseStatus::kContentNotAccepted);
    peers.directory_up = false;
    EXPECT_EQ(send(kAnna, {kBen}).result(), ResponseStatus::kTransientNetworkProblem);
    EXPECT_EQ(fetch(kBen, "x").result(), RetrieveStatus::kTransientNetworkProblem);
    peers.directory_up = true;

    // Not before its time.
    auto later = submission({kBen});
    later.set_relative_time(FieldName::kDeliveryTime, 600);
    const auto sent = post(kAnna, later);
    ASSERT_EQ(sent.result(), ResponseStatus::kOk);
    EXPECT_EQ(fetch(kBen, id_of(sent)).result(), RetrieveStatus::kMessageNotFound);

    using beast_http::verb;
    EXPECT_EQ(exchange(kAnna, verb::post, "/", {1, 2, 3}).status, 400);
    EXPECT_EQ(exchange(kAnna, verb::post, "/", kSubmission, "text/plain").status, 415);
    EXPECT_EQ(exchange(kAnna, verb::delete_, "/x").status, 405);
    EXPECT_EQ(exchange(kAnna, verb::post, "/", Bytes(100000, 'x')).status, 413);
    EXPECT_TRUE(settles_at(1)) << "the one for later";
}

} // namespace
