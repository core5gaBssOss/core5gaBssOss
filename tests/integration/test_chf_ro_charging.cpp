// ADR-0839: Ro, an IMS node's Diameter credit control for a voice call, end to end through the CHF
// with a real product catalog and a real balance.
//
//   * A per-minute price is seeded for one rating group, scoped to {"protocol": "Ro"}, so it only
//     matches when the CHF has recognised the request as Ro (Service-Context-Id ...32260@3gpp.org,
//     TS 32.299 7.1.12) and not as Gy.
//   * The call is one SCUR session (TS 32.260 5.3.2.2): CCR-Initial asks for time with
//     Requested-Service-Unit/CC-Time and is answered with Granted-Service-Unit/CC-Time; a
//     CCR-Update reports used seconds and asks again; the CCR-Termination reports the last seconds.
//     The CHF settles the call on all of the seconds the session reported, Updates included.
//   * A subscriber without a balance gets DIAMETER_CREDIT_LIMIT_REACHED in the MSCC, which is
//     what lets the IMS node end the call (TS 32.299 7.1.9, 7.1.11).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <sw/redis++/redis++.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <vector>

#include "../../bss/product-catalog/src/store.hpp"
#include "cap_test_gsmssf.hpp"
#include "diameter_core/avp.hpp"
#include "diameter_core/dictionary.hpp"
#include "diameter_core/header.hpp"
#include "nchf_client.hpp"
#include "ro_client.hpp"
#include "spawn_guard.hpp"
#include "tcp_relay.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace dict = diameter_core::dictionary;

// Far from the lab catalog's 1..11 and from the CAP test's 4242.
constexpr std::uint32_t kRatingGroup = 4390;
constexpr const char* kPayingImsi = "999700000439001";
constexpr const char* kBrokeImsi = "999700000439002";
constexpr const char* kTalkingImsi = "999700000439003";
constexpr std::uint32_t kGrantSeconds = 300; // the price's unitOfMeasure: 5 MIN

std::string conninfo() {
    if (const char* env = std::getenv("TEST_POSTGRES_URL")) {
        return env;
    }
    return "postgresql://postgres@127.0.0.1:5434/charging";
}

std::string log_file(const std::string& tag) {
    return (std::filesystem::temp_directory_path() / ("ro-charging-" + tag + ".log")).string();
}

bool wait_for_line(const std::string& path, const std::string& needle, std::chrono::seconds limit) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline) {
        std::ifstream in(path);
        std::string line;
        while (std::getline(in, line)) {
            if (line.find(needle) != std::string::npos) {
                return true;
            }
        }
        std::this_thread::sleep_for(200ms);
    }
    return false;
}

void seed_offering(product_catalog::ProductOfferingStore& offerings,
                   product_catalog::ProductOfferingPriceStore& prices,
                   const json& charging_scope = {{"protocol", "Ro"}}) {
    bss_sid::ProductOfferingPrice price{};
    price.name = "Ro Test Per-Minute Voice";
    price.priceType = "usage";
    price.lifecycleStatus = "Active";
    price.unitOfMeasure = bss_sid::Quantity{5.0, "MIN"};
    bss_sid::Money money;
    money.unit = "EUR";
    money.value = 1.0;
    price.price = money;
    bss_sid::ProductSpecificationCharacteristicValueUse rg;
    rg.id = "rg-ro-test";
    rg.name = "ratingGroup";
    bss_sid::CharacteristicValueSpecification rg_value;
    rg_value.value = json(kRatingGroup);
    rg.productSpecCharacteristicValue.push_back(rg_value);
    price.prodSpecCharValueUse.push_back(rg);
    bss_sid::ProductSpecificationCharacteristicValueUse scope;
    scope.id = "sc-ro-test";
    scope.name = "chargingScope";
    bss_sid::CharacteristicValueSpecification scope_value;
    scope_value.value = charging_scope;
    scope.productSpecCharacteristicValue.push_back(scope_value);
    price.prodSpecCharValueUse.push_back(scope);
    const auto price_id = prices.create(price);

    bss_sid::ProductOffering offering{};
    offering.name = "Ro Test Voice Offering";
    offering.lifecycleStatus = "Active";
    offering.isSellable = true;
    bss_sid::ProductOfferingPriceRef ref;
    ref.id = price_id;
    offering.productOfferingPrice.push_back(ref);
    offerings.create(offering);
}

// The paying subscriber's own bucket (the CHF reserves on the bucket named by the SUPI when no
// shared bucket applies, ADR-0307); the broke one has an empty one.
void seed_balances() {
    pqxx::connection c(conninfo());
    pqxx::work t(c);
    for (const char* imsi : {kPayingImsi, kBrokeImsi, kTalkingImsi}) {
        t.exec("DELETE FROM balance_mgmt.bucket WHERE id = $1",
               pqxx::params{std::string("imsi-") + imsi});
    }
    t.exec("INSERT INTO balance_mgmt.bucket (id, usage_type, remaining_value_unit, "
           "remaining_value_amount, status) VALUES ($1,'monetary','EUR',100,'active'), "
           "($2,'monetary','EUR',100,'active')",
           pqxx::params{std::string("imsi-") + kPayingImsi, std::string("imsi-") + kTalkingImsi});
    t.exec("INSERT INTO balance_mgmt.bucket (id, usage_type, remaining_value_unit, "
           "remaining_value_amount, status) VALUES ($1,'monetary','EUR',0,'active')",
           pqxx::params{std::string("imsi-") + kBrokeImsi});
    t.commit();
}

double remaining(const std::string& bucket) {
    pqxx::connection c(conninfo());
    pqxx::work t(c);
    return t
        .exec_params1(
            "SELECT remaining_value_amount::float8 FROM balance_mgmt.bucket WHERE id = $1",
            bucket)[0]
        .as<double>();
}

double held(const std::string& bucket) {
    pqxx::connection c(conninfo());
    pqxx::work t(c);
    return t
        .exec_params1("SELECT reserved_value_amount::float8 FROM balance_mgmt.bucket WHERE id = $1",
                      bucket)[0]
        .as<double>();
}

diameter_core::Avp
make(std::uint32_t code, std::vector<std::uint8_t> data, std::uint32_t vendor = 0) {
    diameter_core::Avp a;
    a.code = code;
    a.flags = diameter_core::AvpFlag::kMandatory;
    if (vendor != 0) {
        a.flags |= diameter_core::AvpFlag::kVendor;
        a.vendor_id = vendor;
    }
    a.data = std::move(data);
    return a;
}

std::vector<std::uint8_t> group(const std::vector<diameter_core::Avp>& children) {
    std::vector<std::uint8_t> out;
    for (const auto& child : children) {
        diameter_core::encode_avp(out, child);
    }
    return out;
}

// A Ro CCR from an S-CSCF-side CTF: Service-Context-Id for IMS, the IMSI as Subscription-Id, one
// MSCC for the voice rating group with the asked and used seconds, and the IMS-Information.
std::vector<std::uint8_t> ccr(const std::string& session_id,
                              const char* imsi,
                              std::int32_t type,
                              std::uint32_t number,
                              std::optional<std::uint32_t> requested_s,
                              std::optional<std::uint32_t> used_s,
                              bool data = false) { // Gy: octets of an LTE session
    using namespace diameter_core;
    std::vector<Avp> avps = {
        make(dict::Avp::kSessionId, encode_octet_string(session_id)),
        make(dict::Avp::kOriginHost, encode_octet_string("ims-gwf.ims.example")),
        make(dict::Avp::kOriginRealm, encode_octet_string("ims.example")),
        make(dict::Avp::kDestinationRealm, encode_octet_string("example.com")),
        make(dict::Avp::kAuthApplicationId, encode_unsigned32(dict::Dcc::kApplicationId)),
        make(dict::Dcc::kServiceContextId,
             encode_octet_string(data ? "32251@3gpp.org" : "32260@3gpp.org")),
        make(dict::Dcc::kCcRequestType, encode_integer32(type)),
        make(dict::Dcc::kCcRequestNumber, encode_unsigned32(number)),
        make(dict::Dcc::kSubscriptionId,
             group({make(dict::Dcc::kSubscriptionIdType,
                         encode_integer32(dict::Dcc::SubscriptionIdType::kEndUserImsi)),
                    make(dict::Dcc::kSubscriptionIdData, encode_octet_string(imsi))}))};
    std::vector<Avp> mscc = {make(dict::Dcc::kRatingGroup, encode_unsigned32(kRatingGroup))};
    const auto units = [&](std::uint32_t n) {
        return group({data ? make(dict::Dcc::kCcTotalOctets, encode_unsigned64(n))
                           : make(dict::Dcc::kCcTime, encode_unsigned32(n))});
    };
    if (requested_s.has_value()) {
        mscc.push_back(make(dict::Dcc::kRequestedServiceUnit, units(*requested_s)));
    }
    if (used_s.has_value()) {
        mscc.push_back(make(dict::Dcc::kUsedServiceUnit, units(*used_s)));
    }
    avps.push_back(make(dict::Dcc::kMultipleServicesCreditControl, group(mscc)));
    if (!data) {
        const auto v = dict::Ro::kVendorId;
        avps.push_back(make(
            dict::Ro::kServiceInformation,
            group({make(
                dict::Ro::kImsInformation,
                group({make(dict::Ro::kRoleOfNode, encode_integer32(0), v),
                       make(dict::Ro::kNodeFunctionality, encode_integer32(0), v),
                       make(dict::Ro::kCallingPartyAddress,
                            encode_octet_string("sip:" + std::string(imsi) + "@ims.example"),
                            v),
                       make(dict::Ro::kCalledPartyAddress, encode_octet_string("tel:+15550199"), v),
                       make(dict::Ro::kImsChargingIdentifier, encode_octet_string(session_id), v)}),
                v)}),
            v));
    }

    std::vector<std::uint8_t> body;
    for (const auto& a : avps) {
        encode_avp(body, a);
    }
    Header h;
    h.flags = CommandFlag::kRequest;
    h.command_code = dict::Command::kCreditControl;
    h.application_id = dict::Dcc::kApplicationId;
    h.hop_by_hop_id = 0x4390 + number;
    h.end_to_end_id = 0x9340 + number;
    auto msg = encode_header(h, static_cast<std::uint32_t>(body.size()));
    msg.insert(msg.end(), body.begin(), body.end());
    return msg;
}

std::vector<std::uint8_t> cer() {
    using namespace diameter_core;
    const auto body =
        group({make(dict::Avp::kOriginHost, encode_octet_string("ims-gwf.ims.example")),
               make(dict::Avp::kOriginRealm, encode_octet_string("ims.example"))});
    Header h;
    h.flags = CommandFlag::kRequest;
    h.command_code = dict::Command::kCapabilitiesExchange;
    h.hop_by_hop_id = 1;
    h.end_to_end_id = 1;
    auto msg = encode_header(h, static_cast<std::uint32_t>(body.size()));
    msg.insert(msg.end(), body.begin(), body.end());
    return msg;
}

std::optional<std::vector<diameter_core::Avp>> read_answer(boost::asio::ip::tcp::socket& sock) {
    boost::system::error_code ec;
    std::vector<std::uint8_t> head(20);
    boost::asio::read(sock, boost::asio::buffer(head), ec);
    if (ec) {
        return std::nullopt;
    }
    std::size_t offset = 0;
    std::uint32_t length = 0;
    if (!diameter_core::decode_header(head, offset, length).has_value()) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> body(length);
    boost::asio::read(sock, boost::asio::buffer(body), ec);
    if (ec) {
        return std::nullopt;
    }
    return diameter_core::decode_avps(body);
}

struct Answer {
    std::int32_t result_code = 0;
    std::optional<std::int32_t> mscc_result_code;
    std::optional<std::uint32_t> granted_s;
    std::optional<std::uint32_t> validity_s;
};

Answer summarise(const std::vector<diameter_core::Avp>& avps) {
    Answer out;
    if (const auto* rc = diameter_core::find_avp(avps, dict::Avp::kResultCode); rc != nullptr) {
        out.result_code = diameter_core::decode_integer32(rc->data).value_or(0);
    }
    const auto* mscc = diameter_core::find_avp(avps, dict::Dcc::kMultipleServicesCreditControl);
    const auto inner = mscc != nullptr ? diameter_core::decode_avps(mscc->data) : std::nullopt;
    if (!inner.has_value()) {
        return out;
    }
    if (const auto* rc = diameter_core::find_avp(*inner, dict::Avp::kResultCode); rc != nullptr) {
        out.mscc_result_code = diameter_core::decode_integer32(rc->data);
    }
    if (const auto* valid = diameter_core::find_avp(*inner, dict::Dcc::kValidityTime);
        valid != nullptr) {
        out.validity_s = diameter_core::decode_unsigned32(valid->data);
    }
    if (const auto* gsu = diameter_core::find_avp(*inner, dict::Dcc::kGrantedServiceUnit);
        gsu != nullptr) {
        if (const auto units = diameter_core::decode_avps(gsu->data); units.has_value()) {
            if (const auto* t = diameter_core::find_avp(*units, dict::Dcc::kCcTime); t != nullptr) {
                out.granted_s = diameter_core::decode_unsigned32(t->data);
            }
        }
    }
    return out;
}

Answer transact(boost::asio::ip::tcp::socket& sock, const std::vector<std::uint8_t>& request) {
    boost::system::error_code ec;
    boost::asio::write(sock, boost::asio::buffer(request), ec);
    if (ec) {
        return {};
    }
    const auto avps = read_answer(sock);
    return avps.has_value() ? summarise(*avps) : Answer{};
}

// The line items the CHF's bill run makes for one subscriber, oldest first.
json billed_items(const std::string& supi) {
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    nf_test::register_test_af();
    sbi_core::OAuth2Client tokens(nf_test::test_af_client(),
                                  std::string(nf_test::kTestNrfBase) + "/oauth2/token",
                                  nf_test::kTestAfInstanceId,
                                  "internal-billing",
                                  "CHF");
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7784/internal-billing/v1/runs";
    req.headers.emplace("authorization", "Bearer " + tokens.get_bearer_token().value_or(""));
    req.headers.emplace("content-type", "application/json");
    req.body = json{{"billingAccountId", "acc-ro"},
                    {"billNo", "bill-ro"},
                    {"subscriberIdentifier", supi},
                    {"periodStart", "2020-01-01 00:00:00"},
                    {"periodEnd", "2100-01-01 00:00:00"}}
                   .dump();
    const auto resp = client.send(req);
    return resp && resp->status == 201 ? json::parse(resp->body).at("appliedCustomerBillingRate")
                                       : json::array();
}

} // namespace

TEST(ChfRoCharging, AVoiceCallIsGrantedMinutesAndSettledOnEverySecondItReported) {
    ASSERT_NO_THROW({ pqxx::connection probe(conninfo()); })
        << "the catalog and balance database must be reachable, or this test proves nothing";
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices);
    seed_balances();

    const std::string chf_log = log_file("chf");
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH, chf_log.c_str());
    ASSERT_GT(chf.pid(), 0);
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort))
        << "chf's Diameter port never opened";
    {
        sbi_core::http2::TlsConfig tls{
            .cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
        };
        sbi_core::http2::Client probe(std::move(tls));
        const auto reachable = [&](const std::string& url) {
            for (int attempt = 0; attempt < 200; ++attempt) {
                sbi_core::http2::ClientRequest req;
                req.method = "GET";
                req.url = url;
                if (probe.send(req).has_value()) {
                    return true;
                }
                std::this_thread::sleep_for(100ms);
            }
            return false;
        };
        ASSERT_TRUE(reachable(
            "https://127.0.0.1:7785/tmf-api/productCatalogManagement/v4/productOffering"));
        ASSERT_TRUE(reachable("https://127.0.0.1:7786/tmf-api/prepayBalanceManagement/v4/bucket"));
    }

    boost::asio::io_context ioc;
    boost::asio::ip::tcp::socket sock(ioc);
    boost::system::error_code ec;
    sock.connect({boost::asio::ip::make_address("127.0.0.1"), diameter_core::kDiameterTcpPort}, ec);
    ASSERT_FALSE(ec) << ec.message();
    boost::asio::write(sock, boost::asio::buffer(cer()), ec);
    ASSERT_TRUE(read_answer(sock).has_value()) << "no CEA";

    const double before = remaining(std::string("imsi-") + kPayingImsi);
    const std::string call = "ims-gwf.ims.example;ro-call;1";
    const auto initial = transact(
        sock, ccr(call, kPayingImsi, dict::Dcc::CcRequestType::kInitial, 0, 300, std::nullopt));
    EXPECT_EQ(initial.result_code, dict::ResultCode::kDiameterSuccess);
    EXPECT_FALSE(initial.mscc_result_code.has_value());
    EXPECT_EQ(initial.granted_s, std::optional<std::uint32_t>(kGrantSeconds))
        << "the per-minute price scoped to Ro grants its 5 minutes as CC-Time";

    // 240 s used of the first 5 minutes; the call goes on and asks again.
    const auto update =
        transact(sock, ccr(call, kPayingImsi, dict::Dcc::CcRequestType::kUpdate, 1, 300, 240));
    EXPECT_EQ(update.result_code, dict::ResultCode::kDiameterSuccess);
    EXPECT_EQ(update.granted_s, std::optional<std::uint32_t>(kGrantSeconds));

    // The call ends 90 s later: 330 s in all, of 600 s granted.
    const auto termination = transact(
        sock, ccr(call, kPayingImsi, dict::Dcc::CcRequestType::kTermination, 2, std::nullopt, 90));
    EXPECT_EQ(termination.result_code, dict::ResultCode::kDiameterSuccess);
    ASSERT_TRUE(wait_for_line(chf_log, "Ro CCR-T finalize", 10s))
        << "the call was not settled as Ro";
    EXPECT_TRUE(wait_for_line(chf_log, "330 of 600 s", 2s))
        << "the settlement must count the 240 s the Update reported as well as the CCR-T's 90 s";
    const double after = remaining(std::string("imsi-") + kPayingImsi);
    EXPECT_NEAR(before - after, 330.0 / 600.0 * 2.0, 0.01)
        << "two 1 EUR reservations, debited for 330 of the 600 granted seconds";

    // ADR-0849: the bill made from the call's final CDR asks for the same amount.
    json items;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            items = billed_items(std::string("imsi-") + kPayingImsi);
            return !items.empty();
        },
        30s))
        << "the call never reached the bill";
    const auto amount = items.back().at("taxExcludedAmount");
    EXPECT_NEAR(amount.at("value").get<double>(), 330.0 / 600.0 * 2.0, 0.01);
    EXPECT_EQ(amount.at("unit"), "EUR");
}

TEST(ChfRoCharging, ASubscriberWithoutBalanceGetsCreditLimitReached) {
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices);
    seed_balances();

    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));
    std::this_thread::sleep_for(1s);

    boost::asio::io_context ioc;
    boost::asio::ip::tcp::socket sock(ioc);
    boost::system::error_code ec;
    sock.connect({boost::asio::ip::make_address("127.0.0.1"), diameter_core::kDiameterTcpPort}, ec);
    ASSERT_FALSE(ec) << ec.message();
    boost::asio::write(sock, boost::asio::buffer(cer()), ec);
    ASSERT_TRUE(read_answer(sock).has_value()) << "no CEA";

    const auto initial = transact(sock,
                                  ccr("ims-gwf.ims.example;ro-call;2",
                                      kBrokeImsi,
                                      dict::Dcc::CcRequestType::kInitial,
                                      0,
                                      300,
                                      std::nullopt));
    EXPECT_EQ(initial.result_code, dict::ResultCode::kDiameterSuccess);
    EXPECT_EQ(initial.mscc_result_code,
              std::optional<std::int32_t>(dict::ResultCode::kDiameterCreditLimitReached))
        << "the IMS node needs this to end the call (TS 32.299 7.1.11)";
    EXPECT_FALSE(initial.granted_s.has_value());
}

// ADR-0841: the IMS-GWF's own Diameter client (CER/CEA, then CCR-I, -U, -T) against the real CHF:
// the same call as above, settled the same way.
TEST(ChfRoCharging, TheImsGwfClientIsGrantedAndSettledByTheRealChf) {
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices);
    seed_balances();

    const std::string chf_log = log_file("chf-imsgwf");
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH, chf_log.c_str());
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));
    std::this_thread::sleep_for(1s);

    imsgwf::RoClient ro({.host = "127.0.0.1",
                         .port = diameter_core::kDiameterTcpPort,
                         .self = {.origin_host = "imsgwf.ims.example",
                                  .origin_realm = "ims.example",
                                  .destination_realm = "5gc-r19.local",
                                  .host_ipv4 = 0x7f000001},
                         .answer_within = 5000ms,
                         .watchdog = 30s});
    for (int i = 0; i < 50 && !ro.connected(); ++i) {
        std::this_thread::sleep_for(100ms);
    }
    ASSERT_TRUE(ro.connected()) << "no CEA from the CHF";

    const double before = remaining(std::string("imsi-") + kPayingImsi);
    imsgwf::ChargingRequest call{.session_id = "imsgwf.ims.example;ro-call;3",
                                 .type = dict::Dcc::CcRequestType::kInitial,
                                 .number = 0,
                                 .imsi = kPayingImsi,
                                 .served_user = std::string("sip:") + kPayingImsi + "@ims.example",
                                 .originating = true,
                                 .calling_party =
                                     std::string("sip:") + kPayingImsi + "@ims.example",
                                 .called_party = "tel:+15550199",
                                 .icid = "icid-imsgwf-1",
                                 .rating_group = kRatingGroup,
                                 .requested_s = 300,
                                 .used_s = std::nullopt};
    const auto initial = ro.charge(call);
    ASSERT_TRUE(initial.has_value()) << "no CCA-I";
    EXPECT_EQ(initial->result, dict::ResultCode::kDiameterSuccess);
    EXPECT_EQ(initial->granted_s, std::optional<std::uint32_t>(kGrantSeconds));

    call.type = dict::Dcc::CcRequestType::kUpdate;
    call.number = 1;
    call.used_s = 240;
    const auto update = ro.charge(call);
    ASSERT_TRUE(update.has_value());
    EXPECT_EQ(update->granted_s, std::optional<std::uint32_t>(kGrantSeconds));

    call.type = dict::Dcc::CcRequestType::kTermination;
    call.number = 2;
    call.requested_s.reset();
    call.used_s = 90;
    const auto end = ro.charge(call);
    ASSERT_TRUE(end.has_value());
    EXPECT_EQ(end->result, dict::ResultCode::kDiameterSuccess);
    ASSERT_TRUE(wait_for_line(chf_log, "330 of 600 s", 10s));
    EXPECT_NEAR(before - remaining(std::string("imsi-") + kPayingImsi), 330.0 / 600.0 * 2.0, 0.01);
}

// ADR-0904, N45: the same call over Nchf, as shipped (the CHF's usage_settlement_mode is
// "release_figure", which is how the SMF reports and not how a call does).
TEST(ChfImsNchfCharging, ACallOverNchfIsGrantedAndSettledOnAllItsSeconds) {
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    // A price for IMS calls, over Ro or over Nchf.
    seed_offering(offerings, prices, json::object({{"chargingInformationType", "IMS"}}));
    seed_balances();

    const std::string chf_log = log_file("chf-n45");
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH, chf_log.c_str());
    ASSERT_TRUE(nf_test::wait_tcp_listening(7784));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));

    constexpr const char* kGateway = "0904aaaa-0000-4000-8000-000000000001";
    const sbi_core::http2::TlsConfig tls{.cert_path = CERTS_DIR "/imsgwf/cert.pem",
                                         .key_path = CERTS_DIR "/imsgwf/key.pem",
                                         .ca_path = CERTS_DIR "/ca/ca.crt"};
    nf_test::register_test_nf(kGateway, "IMS_AS");
    std::this_thread::sleep_for(1s); // the CHF's own registration
    sbi_core::install_default_token_source(
        tls, std::string(nf_test::kTestNrfBase) + "/oauth2/token", kGateway);
    imsgwf::NchfClient nchf(tls,
                            {.chf_base_url = "https://127.0.0.1:7784",
                             .nf_instance_id = kGateway,
                             .answer_within = 5000ms});

    const auto account = std::string("imsi-") + kPayingImsi;
    const double before = remaining(account);
    imsgwf::ChargingRequest call{.session_id = "imsgwf.ims.example;" + sbi_core::generate_uuid_v4(),
                                 .call_id = "call-n45@ims.example",
                                 .type = dict::Dcc::CcRequestType::kInitial,
                                 .imsi = kPayingImsi,
                                 .served_user = "tel:+15550101",
                                 .calling_party = "tel:+15550101",
                                 .called_party = "tel:+15550199",
                                 .icid = "icid-n45",
                                 .rating_group = kRatingGroup,
                                 .requested_s = 300};
    const auto initial = nchf.charge(call);
    ASSERT_TRUE(initial.has_value()) << "the CHF did not take the call";
    EXPECT_EQ(initial->granted_s, std::optional<std::uint32_t>(kGrantSeconds));
    ASSERT_FALSE(initial->resource.empty());

    call.resource = initial->resource;
    call.type = dict::Dcc::CcRequestType::kUpdate;
    call.number = 1;
    call.used_s = 240;
    for (int i = 0; i < 2; ++i) { // the same report twice counts once
        const auto update = nchf.charge(call);
        ASSERT_TRUE(update.has_value());
        EXPECT_EQ(update->granted_s, std::optional<std::uint32_t>(kGrantSeconds));
    }

    call.type = dict::Dcc::CcRequestType::kTermination;
    call.number = 2;
    call.requested_s.reset();
    call.used_s = 90;
    const auto end = nchf.charge(call);
    ASSERT_TRUE(end.has_value());
    EXPECT_EQ(end->result, dict::ResultCode::kDiameterSuccess);
    EXPECT_TRUE(wait_for_line(chf_log, "330 of 600 s", 5s))
        << "the 240 s of the update count as well as the last 90 s";
    EXPECT_NEAR(before - remaining(account), 330.0 / 600.0 * 2.0, 0.01);

    // Without money there are no seconds, and nothing stays open at the CHF.
    call.session_id = "imsgwf.ims.example;" + sbi_core::generate_uuid_v4();
    call.resource.clear();
    call.type = dict::Dcc::CcRequestType::kInitial;
    call.number = 0;
    call.imsi = kBrokeImsi;
    call.requested_s = 300;
    call.used_s.reset();
    const auto broke = nchf.charge(call);
    sbi_core::http2::Client::set_default_token_source({});
    ASSERT_TRUE(broke.has_value());
    EXPECT_EQ(broke->unit_result, dict::ResultCode::kDiameterCreditLimitReached);
    EXPECT_FALSE(broke->granted_s.has_value());
    EXPECT_TRUE(wait_for_line(
        chf_log, broke->resource.substr(broke->resource.rfind('/') + 1) + " -- reserved 0", 5s));
}

// ADR-0955 (RFC 8506 clause 7, table 6: "Session supervision timer Tcc expired: Release reserved
// units"): the sessions that no client ends.
namespace {

class EnvValue {
public:
    EnvValue(const char* name, const char* value) : name_(name) { ::setenv(name, value, 1); }
    ~EnvValue() { ::unsetenv(name_); }
    EnvValue(const EnvValue&) = delete;
    EnvValue& operator=(const EnvValue&) = delete;

private:
    const char* name_;
};

sw::redis::Redis chf_store() {
    const char* url = std::getenv("CHF_REDIS_URL");
    return sw::redis::Redis(url != nullptr ? url : "tcp://127.0.0.1:6379");
}

constexpr const char* kDeadlines = "chf:credit:deadlines";

bool connect_peer(boost::asio::ip::tcp::socket& sock) {
    boost::system::error_code ec;
    sock.connect({boost::asio::ip::make_address("127.0.0.1"), diameter_core::kDiameterTcpPort}, ec);
    if (ec) {
        return false;
    }
    boost::asio::write(sock, boost::asio::buffer(cer()), ec);
    return read_answer(sock).has_value();
}

} // namespace

TEST(ChfCreditSession, ACallThatNobodyEndsIsClosedOnWhatItReportedAlsoAfterTheChfDied) {
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices);
    seed_balances();
    chf_store().del(kDeadlines); // the open sessions of the tests before are not this one's
    const EnvValue validity("CHF_CREDIT_SESSION_VALIDITY_SECONDS", "2"); // closed after 4 s
    const std::string chf_log = log_file("chf-abandoned");
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH, chf_log.c_str());
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));
    std::this_thread::sleep_for(1s);

    namespace type = dict::Dcc::CcRequestType;
    const std::string account = std::string("imsi-") + kPayingImsi;
    const double before = remaining(account);
    const std::string run = sbi_core::generate_uuid_v4();
    boost::asio::io_context ioc;
    {
        boost::asio::ip::tcp::socket sock(ioc);
        ASSERT_TRUE(connect_peer(sock));
        const auto initial = transact(
            sock, ccr("gave-up;" + run, kPayingImsi, type::kInitial, 0, 300, std::nullopt));
        ASSERT_EQ(initial.granted_s, std::optional<std::uint32_t>(kGrantSeconds));
        EXPECT_EQ(initial.validity_s, std::optional<std::uint32_t>(2));
        const auto update =
            transact(sock, ccr("gave-up;" + run, kPayingImsi, type::kUpdate, 1, 300, 240));
        ASSERT_EQ(update.granted_s, std::optional<std::uint32_t>(kGrantSeconds));
    }
    EXPECT_GT(held(account), 1.9) << "two grants of 1 EUR";
    ::kill(chf.pid(), SIGKILL);
    chf.wait_for_exit();
    chf = nf_test::SpawnedProcess(CHF_PATH, chf_log.c_str());
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));

    // Meanwhile a call that goes on, and one that says nothing for too long.
    boost::asio::ip::tcp::socket sock(ioc);
    ASSERT_TRUE(connect_peer(sock));
    const std::string talking = "talking;" + run;
    const std::string silent = "silent;" + run;
    ASSERT_EQ(transact(sock, ccr(talking, kTalkingImsi, type::kInitial, 0, 300, std::nullopt))
                  .result_code,
              dict::ResultCode::kDiameterSuccess);
    ASSERT_EQ(
        transact(sock, ccr(silent, kPayingImsi, type::kInitial, 0, 300, std::nullopt)).result_code,
        dict::ResultCode::kDiameterSuccess);
    for (std::uint32_t i = 1; i <= 8; ++i) {
        std::this_thread::sleep_for(1s);
        EXPECT_EQ(transact(sock, ccr(talking, kTalkingImsi, type::kUpdate, i, 300, 1)).result_code,
                  dict::ResultCode::kDiameterSuccess)
            << "a call that reports is not closed, second " << i;
    }
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return held(account) < 1e-6; }, 15s))
        << held(account) << " still held for calls that nobody will end";
    EXPECT_NEAR(before - remaining(account), 240.0 / 600.0 * 2.0, 0.01)
        << "what the first call reported before its client went away, and nothing for the second";

    for (const auto t : {type::kUpdate, type::kTermination}) {
        EXPECT_EQ(transact(sock, ccr(silent, kPayingImsi, t, 1, std::nullopt, 60)).result_code,
                  dict::ResultCode::kDiameterUnknownSessionId);
    }
    EXPECT_NEAR(before - remaining(account), 240.0 / 600.0 * 2.0, 0.01);
    // ADR-0957: what Valkey has of a session goes away some time after its end, not before.
    auto valkey = chf_store();
    std::vector<std::string> open;
    valkey.zrange(kDeadlines, 0, -1, std::back_inserter(open));
    ASSERT_EQ(open.size(), 1U) << "the call that goes on";
    const auto data = "chf:cdr:content:" + open.front();
    EXPECT_EQ(valkey.ttl(data), -1);
    EXPECT_EQ(transact(sock, ccr(talking, kTalkingImsi, type::kTermination, 9, std::nullopt, 1))
                  .result_code,
              dict::ResultCode::kDiameterSuccess);
    EXPECT_TRUE(wait_for_line(chf_log, "9 of 2700 s", 5s));
    EXPECT_GT(valkey.ttl(data), 3500);
    EXPECT_LE(valkey.ttl(data), 3600);
    EXPECT_EQ(valkey.zcard(kDeadlines), 0);

    json items;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            items = billed_items(account);
            return !items.empty() &&
                   items.back().at("taxExcludedAmount").at("value").get<double>() > 0.79;
        },
        30s))
        << "the closed call never reached the bill: " << items.dump();
}

// ADR-0958: the CHF or its Valkey goes away between the balance's yes and the session's count.
namespace {

constexpr const char* kOpenSettlements = "chf:settlement:open";

// Keeps the balance from answering a reservation of one account until release().
class HeldBalance {
public:
    explicit HeldBalance(const std::string& account) : connection_(conninfo()), work_(connection_) {
        work_.exec("SELECT 1 FROM balance_mgmt.bucket WHERE id = $1 FOR UPDATE",
                   pqxx::params{account});
    }
    // True once a reservation waits for the account.
    static bool asked() {
        return nf_test::wait_until_ready(
            [] {
                pqxx::connection c(conninfo());
                pqxx::work t(c);
                return t.exec("SELECT count(*) FROM pg_stat_activity WHERE wait_event_type = "
                              "'Lock' AND query LIKE 'UPDATE balance_mgmt.bucket%'")
                           .one_row()[0]
                           .as<int>() == 1;
            },
            10s);
    }
    void release() { work_.commit(); }

private:
    pqxx::connection connection_;
    pqxx::work work_;
};

} // namespace

// ADR-0974: one peer sends all its calls over one connection. A call whose account is slow must not
// hold up the others, and its own requests must still be served in their order.
TEST(ChfDiameterLanes, ASlowCallDoesNotHoldUpAnotherOneOfTheSamePeer) {
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices);
    seed_balances();
    const std::string chf_log = log_file("chf-lanes");
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH, chf_log.c_str());
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));
    std::this_thread::sleep_for(1s);

    namespace type = dict::Dcc::CcRequestType;
    const std::string account = std::string("imsi-") + kPayingImsi;
    const double before = remaining(account);
    const std::string slow_call = "slow;" + sbi_core::generate_uuid_v4();
    // Two calls can have the same lane; this one has another (32 in config/chf.json, 8 divides it).
    const auto lane = [](const std::string& id) { return std::hash<std::string>{}(id) % 8; };
    std::string quick_call;
    do {
        quick_call = "quick;" + sbi_core::generate_uuid_v4();
    } while (lane(quick_call) == lane(slow_call));

    boost::asio::io_context ioc;
    boost::asio::ip::tcp::socket sock(ioc);
    ASSERT_TRUE(connect_peer(sock));
    const timeval limit{.tv_sec = 5, .tv_usec = 0};
    ::setsockopt(sock.native_handle(), SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    const auto session_of = [](const std::optional<std::vector<diameter_core::Avp>>& avps) {
        const auto* id =
            avps.has_value() ? diameter_core::find_avp(*avps, dict::Avp::kSessionId) : nullptr;
        return id != nullptr ? diameter_core::decode_octet_string(id->data).value_or("") : "";
    };
    const auto number_of = [](const std::vector<diameter_core::Avp>& avps) {
        const auto* n = diameter_core::find_avp(avps, dict::Dcc::kCcRequestNumber);
        return n != nullptr ? diameter_core::decode_unsigned32(n->data) : std::nullopt;
    };

    HeldBalance held_up(account);
    // Three requests at once: were they not served in order, the update would find no session.
    auto three = ccr(slow_call, kPayingImsi, type::kInitial, 0, 300, std::nullopt);
    for (const auto& next :
         {ccr(slow_call, kPayingImsi, type::kUpdate, 1, 300, 300),
          ccr(slow_call, kPayingImsi, type::kTermination, 2, std::nullopt, 60)}) {
        three.insert(three.end(), next.begin(), next.end());
    }
    boost::asio::write(sock, boost::asio::buffer(three));
    ASSERT_TRUE(HeldBalance::asked());

    boost::asio::write(
        sock,
        boost::asio::buffer(ccr(quick_call, kTalkingImsi, type::kInitial, 0, 300, std::nullopt)));
    const auto quick = read_answer(sock);
    ASSERT_TRUE(quick.has_value()) << "no answer while the other call waits";
    EXPECT_EQ(session_of(quick), quick_call);
    EXPECT_EQ(summarise(*quick).granted_s, std::optional<std::uint32_t>(kGrantSeconds));

    held_up.release();
    for (std::uint32_t number = 0; number < 3; ++number) {
        SCOPED_TRACE(number);
        const auto answer = read_answer(sock);
        ASSERT_TRUE(answer.has_value());
        EXPECT_EQ(session_of(answer), slow_call);
        EXPECT_EQ(number_of(*answer), std::optional<std::uint32_t>(number));
        EXPECT_EQ(summarise(*answer).result_code, dict::ResultCode::kDiameterSuccess);
    }
    // 360 s at 1 EUR for 5 minutes.
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return held(account) < 1e-6; }, 10s));
    EXPECT_NEAR(before - remaining(account), 1.2, 1e-6);
    EXPECT_EQ(transact(sock, ccr(quick_call, kTalkingImsi, type::kTermination, 1, std::nullopt, 0))
                  .result_code,
              dict::ResultCode::kDiameterSuccess);
}

namespace {

// The programs that start meanwhile get this limit of open files, as from Docker or systemd.
class OpenFilesLimit {
public:
    explicit OpenFilesLimit(rlim_t limit) {
        ::getrlimit(RLIMIT_NOFILE, &before_);
        auto lower = before_;
        lower.rlim_cur = limit;
        ::setrlimit(RLIMIT_NOFILE, &lower);
    }
    ~OpenFilesLimit() { ::setrlimit(RLIMIT_NOFILE, &before_); }
    OpenFilesLimit(const OpenFilesLimit&) = delete;
    OpenFilesLimit& operator=(const OpenFilesLimit&) = delete;

private:
    rlimit before_{};
};

} // namespace

// ADR-1060: each lane keeps connections of its own. The load run of v0.5.0 stopped when 8 peers
// with 32 lanes each had used up the 1,024 open files that a program gets by default. Here it gets
// 256, fewer than there are lanes, so that it does not depend on how many each lane needs.
TEST(ChfDiameterLanes, EveryLaneOfEightPeersCanWorkAtTheSameTime) {
    constexpr std::size_t kPeers = 8;
    constexpr std::size_t kLanes = 32; // config/chf.json
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices);
    seed_balances();
    const std::string account = std::string("imsi-") + kPayingImsi;
    {
        pqxx::connection c(conninfo());
        pqxx::work t(c);
        t.exec("UPDATE balance_mgmt.bucket SET remaining_value_amount = 1000 WHERE id = $1",
               pqxx::params{account});
        t.commit();
    }
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    std::optional<nf_test::SpawnedProcess> balance;
    std::optional<nf_test::SpawnedProcess> chf;
    {
        const OpenFilesLimit few(256);
        balance.emplace(BALANCE_MANAGEMENT_PATH);
        chf.emplace(CHF_PATH, log_file("chf-all-lanes").c_str());
    }
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));
    std::this_thread::sleep_for(1s);

    namespace type = dict::Dcc::CcRequestType;
    boost::asio::io_context ioc;
    std::vector<boost::asio::ip::tcp::socket> peers;
    std::vector<std::vector<std::string>> sessions(kPeers); // one for each lane
    for (std::size_t p = 0; p < kPeers; ++p) {
        ASSERT_TRUE(connect_peer(peers.emplace_back(ioc)));
        const timeval limit{.tv_sec = 20, .tv_usec = 0};
        ::setsockopt(peers.back().native_handle(), SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
        for (std::size_t lane = 0; lane < kLanes; ++lane) {
            std::string id;
            do {
                id = "lane;" + sbi_core::generate_uuid_v4();
            } while (std::hash<std::string>{}(id) % kLanes != lane);
            sessions[p].push_back(std::move(id));
        }
    }
    std::size_t granted = 0;
    std::size_t ended = 0;
    const auto all_at_once = [&](std::int32_t what, std::uint32_t number, std::size_t& good) {
        for (std::size_t p = 0; p < kPeers; ++p) {
            std::vector<std::uint8_t> requests;
            for (const auto& id : sessions[p]) {
                const bool first = what == type::kInitial;
                const auto one = ccr(id,
                                     kPayingImsi,
                                     what,
                                     number,
                                     first ? std::optional<std::uint32_t>(300) : std::nullopt,
                                     first ? std::nullopt : std::optional<std::uint32_t>(300));
                requests.insert(requests.end(), one.begin(), one.end());
            }
            boost::asio::write(peers[p], boost::asio::buffer(requests));
        }
        for (auto& peer : peers) {
            for (std::size_t i = 0; i < kLanes; ++i) {
                const auto answer = read_answer(peer);
                ASSERT_TRUE(answer.has_value());
                const auto got = summarise(*answer);
                good += got.result_code == dict::ResultCode::kDiameterSuccess &&
                                (what != type::kInitial || got.granted_s == kGrantSeconds)
                            ? 1
                            : 0;
            }
        }
    };
    ASSERT_NO_FATAL_FAILURE(all_at_once(type::kInitial, 0, granted));
    EXPECT_EQ(granted, kPeers * kLanes);
    const auto files =
        std::filesystem::directory_iterator("/proc/" + std::to_string(chf->pid()) + "/fd");
    const auto open = std::distance(begin(files), end(files));
    RecordProperty("open_files", static_cast<int>(open));
    std::printf("open files of the CHF: %td\n", open);
    EXPECT_GT(open, 256) << "the lanes did not need more than the limit: nothing is tested";
    ASSERT_NO_FATAL_FAILURE(all_at_once(type::kTermination, 1, ended));
    EXPECT_EQ(ended, kPeers * kLanes);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return held(account) < 1e-6; }, 20s));
    EXPECT_NEAR(remaining(account), 1000.0 - 256.0, 1e-6) << "256 calls of 5 minutes at 1 EUR";
}

TEST(ChfReservation, MoneyThatNoSessionCountsIsGivenBack) {
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices);
    seed_balances();
    auto store = chf_store();
    store.del({kDeadlines, kOpenSettlements});
    const char* url = std::getenv("CHF_REDIS_URL");
    const std::string direct = url != nullptr ? url : "tcp://127.0.0.1:6379";
    const auto store_port =
        static_cast<std::uint16_t>(std::stoi(direct.substr(direct.rfind(':') + 1)));
    nf_test::TcpRelay relay("127.0.0.1", store_port);
    ASSERT_NE(relay.port(), 0);
    // A request may come again for 2 s; then the outbox looks at what is left, every second.
    const auto config_path = ::testing::TempDir() + "chf_reservation.json";
    {
        std::ifstream in(CHF_CONFIG_TEMPLATE);
        auto config = json::parse(in);
        config["idempotency_claim_seconds"] = 1;
        config["settlement_retry_seconds"] = 1;
        std::ofstream(config_path) << config.dump(1);
    }
    const EnvValue config_file("CHF_CONFIG_FILE", config_path.c_str());
    const std::string chf_log = log_file("chf-reservation");
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    std::optional<nf_test::SpawnedProcess> chf;
    {
        const EnvValue through("CHF_REDIS_URL",
                               ("tcp://127.0.0.1:" + std::to_string(relay.port())).c_str());
        chf.emplace(CHF_PATH, chf_log.c_str());
    }
    if (url != nullptr) {
        ::setenv("CHF_REDIS_URL", direct.c_str(), 1); // EnvValue took it away
    }
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));
    std::this_thread::sleep_for(1s);

    namespace type = dict::Dcc::CcRequestType;
    const std::string account = std::string("imsi-") + kPayingImsi;
    const double before = remaining(account);
    const std::string run = sbi_core::generate_uuid_v4();
    boost::asio::io_context ioc;
    for (const std::string gone : {"valkey", "chf"}) {
        SCOPED_TRACE(gone);
        boost::asio::ip::tcp::socket sock(ioc);
        ASSERT_TRUE(connect_peer(sock));
        HeldBalance slow(account);
        boost::asio::write(
            sock,
            boost::asio::buffer(ccr(gone + ";" + run, kPayingImsi, type::kInitial, 0, 300, {})));
        ASSERT_TRUE(HeldBalance::asked());
        if (gone == "valkey") {
            relay.drop_connections();
            std::this_thread::sleep_for(500ms);
            slow.release();
        } else {
            ::kill(chf->pid(), SIGKILL);
            chf->wait_for_exit();
            slow.release();
            EXPECT_TRUE(nf_test::wait_until_ready([&] { return held(account) > 0.9; }, 5s));
            std::this_thread::sleep_for(1s);
            EXPECT_GT(held(account), 0.9) << "the balance holds it, and there is no CHF";
            chf.emplace(CHF_PATH, chf_log.c_str());
        }
        EXPECT_TRUE(nf_test::wait_until_ready(
            [&] { return held(account) < 1e-6 && store.hlen(kOpenSettlements) == 0; }, 15s))
            << held(account) << " held, open: " << store.hlen(kOpenSettlements);
        EXPECT_NEAR(remaining(account), before, 1e-6);
        ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    }

    // A note that stayed although the session counts its reservation changes nothing, and a request
    // that comes again after its reservation was undone makes another one.
    boost::asio::ip::tcp::socket sock(ioc);
    ASSERT_TRUE(connect_peer(sock));
    store.del(kDeadlines);
    const std::string call = "counted;" + run;
    ASSERT_EQ(
        transact(sock, ccr(call, kPayingImsi, type::kInitial, 0, 300, std::nullopt)).granted_s,
        std::optional<std::uint32_t>(kGrantSeconds));
    EXPECT_EQ(store.hlen(kOpenSettlements), 0);
    std::vector<std::string> open;
    store.zrange(kDeadlines, 0, -1, std::back_inserter(open));
    ASSERT_EQ(open.size(), 1U);
    const auto data = "chf:cdr:content:" + open.front();
    const std::string which = ":" + std::to_string(kRatingGroup) + ":";
    const auto key = store.hget(data, "reservation:0" + which);
    ASSERT_TRUE(static_cast<bool>(key));
    store.hset(kOpenSettlements,
               "undo:" + *key,
               json{{"ref", open.front()},
                    {"undo_in_bucket", account},
                    {"unit", "EUR"},
                    {"supi", account},
                    {"reserved", 1.0},
                    {"description", "left over"},
                    {"key", *key},
                    {"since_ms", 0}}
                   .dump());
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return store.hlen(kOpenSettlements) == 0; }, 10s));
    EXPECT_NEAR(held(account), 1.0, 1e-6) << "the session has it";

    store.hset(data, "reservation:1" + which, "undone-one");
    store.hset(data, "added:undone-one", "undone");
    EXPECT_EQ(transact(sock, ccr(call, kPayingImsi, type::kUpdate, 1, 300, 60)).granted_s,
              std::optional<std::uint32_t>(kGrantSeconds));
    EXPECT_NE(store.hget(data, "reservation:1" + which).value(), "undone-one");
    EXPECT_NEAR(held(account), 2.0, 1e-6);
    EXPECT_EQ(
        transact(sock, ccr(call, kPayingImsi, type::kTermination, 2, std::nullopt, 60)).result_code,
        dict::ResultCode::kDiameterSuccess);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return held(account) < 1e-6; }, 10s));
    EXPECT_NEAR(before - remaining(account), 120.0 / 600.0 * 2.0, 0.01);
}

TEST(ChfCreditSession, ACamelCallWithoutAFinalReportIsClosedOnItsLastReport) {
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices, {{"protocol", "CAP"}});
    seed_balances();
    chf_store().del(kDeadlines); // the open sessions of the tests before are not this one's
    const EnvValue validity("CHF_CREDIT_SESSION_VALIDITY_SECONDS", "2");
    const std::string chf_log = log_file("chf-abandoned-cap");
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH, chf_log.c_str());
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));
    std::this_thread::sleep_for(1s);

    const std::string account = std::string("imsi-") + kPayingImsi;
    const double before = remaining(account);
    nf_test::GsmSsf msc;
    ASSERT_TRUE(msc.connect());
    msc.send_initial_dp(static_cast<std::int32_t>(kRatingGroup), kPayingImsi);
    ASSERT_TRUE(msc.receive());
    msc.send_report(300, /*leg_active=*/true);
    ASSERT_TRUE(msc.receive());
    std::this_thread::sleep_for(5s);
    EXPECT_NEAR(held(account), 2.0, 0.01)
        << "a charging period is longer than the validity: the call is not closed in it";

    // Its time is over: twice the period of 300 s.
    auto valkey = chf_store();
    std::vector<std::string> open;
    valkey.zrange(kDeadlines, 0, -1, std::back_inserter(open));
    ASSERT_FALSE(open.empty());
    for (const auto& ref : open) {
        valkey.zadd(kDeadlines, ref, 1);
    }
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return held(account) < 1e-6; }, 15s));
    EXPECT_NEAR(before - remaining(account), 300.0 / 600.0 * 2.0, 0.01);

    msc.send_final_report(400);
    EXPECT_TRUE(wait_for_line(chf_log, "which was closed before", 5s));
    EXPECT_NEAR(before - remaining(account), 300.0 / 600.0 * 2.0, 0.01) << "not charged twice";
}

// ADR-0985, TS 29.078: an MSC has its calls on one association, at the same time. It holds each
// call until the Continue, a call from a mobile has no calledPartyNumber, and a customer without
// money gets a ReleaseCall.
TEST(ChfCapCalls, AnMscHasSeveralCallsAtOnce) {
    product_catalog::ProductOfferingStore offerings(
        "https://test/tmf-api/productCatalogManagement/v4/productOffering", conninfo(), 1);
    product_catalog::ProductOfferingPriceStore prices(
        "https://test/tmf-api/productCatalogManagement/v4/productOfferingPrice", conninfo(), 1);
    seed_offering(offerings, prices, {{"protocol", "CAP"}});
    seed_balances();
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7786));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7785));
    std::this_thread::sleep_for(1s);

    const std::string first = std::string("imsi-") + kPayingImsi;
    const std::string second = std::string("imsi-") + kTalkingImsi;
    const double first_before = remaining(first);
    const double second_before = remaining(second);
    nf_test::GsmSsf msc;
    ASSERT_TRUE(msc.connect());
    const auto key = static_cast<std::int32_t>(kRatingGroup);
    const auto starts = [&](const char* imsi, std::uint8_t call, bool from_a_mobile) {
        msc.send_initial_dp(key, imsi, call, from_a_mobile);
        const auto answer = msc.reply();
        ASSERT_TRUE(answer.has_value());
        EXPECT_EQ(answer->call, call);
        EXPECT_EQ(answer->granted_s, 300);
        EXPECT_TRUE(answer->goes_on);
        EXPECT_FALSE(answer->ended);
    };
    ASSERT_NO_FATAL_FAILURE(starts(kPayingImsi, 1, false));
    ASSERT_NO_FATAL_FAILURE(starts(kTalkingImsi, 2, true));

    msc.send_report(300, /*active=*/true, 1);
    auto answer = msc.reply();
    ASSERT_TRUE(answer.has_value());
    EXPECT_EQ(answer->call, 1);
    EXPECT_EQ(answer->granted_s, 300);

    msc.send_initial_dp(key, kBrokeImsi, 3);
    answer = msc.reply();
    ASSERT_TRUE(answer.has_value());
    EXPECT_EQ(answer->call, 3);
    EXPECT_TRUE(answer->ended);
    EXPECT_TRUE(answer->released);

    for (const auto& [call, seconds] : {std::pair{std::uint8_t{2}, 60}, {std::uint8_t{1}, 450}}) {
        msc.send_final_report(seconds, call);
        answer = msc.reply();
        ASSERT_TRUE(answer.has_value());
        EXPECT_EQ(answer->call, call);
        EXPECT_TRUE(answer->ended);
        EXPECT_FALSE(answer->released);
    }
    // 1 EUR for 5 minutes.
    EXPECT_TRUE(
        nf_test::wait_until_ready([&] { return held(first) < 1e-6 && held(second) < 1e-6; }, 10s));
    EXPECT_NEAR(first_before - remaining(first), 1.5, 0.001);
    EXPECT_NEAR(second_before - remaining(second), 0.2, 0.001);
}

// ADR-1006: one package for the phone in every network: its 12 minutes are used by an IMS call
// (Ro) and by a 2G/3G call (CAP), its data by an LTE session (Gy). Only the rest is paid.
TEST(ChfIncludedAmounts, ACallOverRoAnotherOverCapAndLteDataUseOnePackage) {
    const auto run = std::to_string(::getpid());
    const std::string purchase = "ps-test-" + run;
    const std::string supi = std::string("imsi-") + kPayingImsi;
    seed_balances();
    {
        pqxx::connection c(conninfo());
        pqxx::work t(c);
        t.exec("INSERT INTO product_catalog.product_offering (id, name, lifecycle_status, "
               "is_sellable) VALUES ($1, 'Every Network', 'Active', true)",
               pqxx::params{"off-" + run});
        const auto price = [&](const char* protocol, double amount, const char* unit, json held) {
            const auto id = "pop-" + run + protocol;
            t.exec("INSERT INTO product_catalog.product_offering_price (id, name, price_type, "
                   "lifecycle_status, price_unit, price_value, unit_of_measure_amount, "
                   "unit_of_measure_units) VALUES ($1, $1, 'usage', 'Active', 'EUR', 1, $2, $3)",
                   pqxx::params{id, amount, unit});
            for (const auto& [name, value] : {std::pair<std::string, json>{"ratingGroup", 4390},
                                              {"chargingScope", {{"protocol", protocol}}},
                                              {"included", std::move(held)}}) {
                const auto use = id + name;
                t.exec("INSERT INTO product_catalog.prod_spec_char_value_use (id, price_id, name) "
                       "VALUES ($1, $2, $3)",
                       pqxx::params{use, id, name});
                t.exec("INSERT INTO product_catalog.char_value_specification "
                       "(char_value_use_id, value) VALUES ($1, $2::jsonb)",
                       pqxx::params{use, value.dump()});
            }
            t.exec("INSERT INTO product_catalog.offering_price_ref (offering_id, price_id) "
                   "VALUES ($1, $2)",
                   pqxx::params{"off-" + run, id});
        };
        const json minutes{{"name", "calls"}, {"amount", 12}, {"unit", "MIN"}};
        price("Ro", 5, "MIN", minutes);
        price("CAP", 5, "MIN", minutes);
        price("Gy", 1, "MB", {{"name", "data"}, {"amount", 1.5}, {"unit", "MB"}});
        const std::string sub = "sub-" + std::string(kPayingImsi);
        t.exec("INSERT INTO subscriber_mgmt.account (id, account_kind) VALUES ($1, 'CONSUMER')",
               pqxx::params{"acc-" + run});
        t.exec("INSERT INTO subscriber_mgmt.subscriber (id, account_id, charging_mode, status) "
               "VALUES ($1, $2, 'PREPAID', 'active') ON CONFLICT (id) DO UPDATE SET status = "
               "'active'",
               pqxx::params{sub, "acc-" + run});
        t.exec("DELETE FROM subscriber_mgmt.resource WHERE subscriber_id = $1", pqxx::params{sub});
        t.exec("INSERT INTO subscriber_mgmt.resource (id, subscriber_id, resource_type, "
               "resource_value, status) VALUES ($1, $2, 'SUPI', $3, 'active')",
               pqxx::params{"res-" + run, sub, supi});
        t.exec("DELETE FROM subscriber_mgmt.product_subscription WHERE subscriber_id = $1",
               pqxx::params{sub});
        t.exec("INSERT INTO subscriber_mgmt.product_subscription (id, subscriber_id, account_id, "
               "product_offering_id, end_date, characteristics) VALUES ($1, $2, $3, $4, now() + "
               "interval '1 day', jsonb_build_object('includedOf', $1::text))",
               pqxx::params{purchase, sub, "acc-" + run, "off-" + run});
        t.exec("INSERT INTO balance_mgmt.bucket (id, name, usage_type, remaining_value_unit, "
               "remaining_value_amount, reserved_value_amount, status) VALUES "
               "($1, 'calls', 'included', 'seconds', 720, 0, 'active'), "
               "($2, 'data', 'included', 'octets', 1500000, 0, 'active')",
               pqxx::params{"inc-" + purchase + "-calls", "inc-" + purchase + "-data"});
        t.commit();
    }
    const auto calls = "inc-" + purchase + "-calls";
    const auto data = "inc-" + purchase + "-data";
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::SpawnedProcess balance(BALANCE_MANAGEMENT_PATH);
    const auto config_path = ::testing::TempDir() + "chf_included.json";
    {
        std::ifstream in(CHF_CONFIG_TEMPLATE);
        auto config = json::parse(in);
        config["customer_products"]["enabled"] = true;
        std::ofstream(config_path) << config.dump(1);
    }
    const EnvValue config_file("CHF_CONFIG_FILE", config_path.c_str());
    nf_test::SpawnedProcess customers(SUBSCRIBER_MANAGEMENT_PATH);
    nf_test::SpawnedProcess chf(CHF_PATH, log_file("chf-included").c_str());
    ASSERT_TRUE(nf_test::wait_tcp_listening(diameter_core::kDiameterTcpPort));
    for (const std::uint16_t port : {7785, 7786, 7787}) {
        ASSERT_TRUE(nf_test::wait_tcp_listening(port));
    }
    std::this_thread::sleep_for(1s);
    boost::asio::io_context ioc;
    boost::asio::ip::tcp::socket sock(ioc);
    sock.connect({boost::asio::ip::make_address("127.0.0.1"), diameter_core::kDiameterTcpPort});
    boost::asio::write(sock, boost::asio::buffer(cer()));
    ASSERT_TRUE(read_answer(sock).has_value());
    namespace type = dict::Dcc::CcRequestType;
    const auto settled = [&](const std::string& bucket) {
        return nf_test::wait_until_ready([&] { return held(bucket) < 1e-6; }, 10s);
    };

    // 330 s over Ro, all of them included.
    const std::string ims = "ims-gwf.ims.example;included;" + run;
    EXPECT_EQ(transact(sock, ccr(ims, kPayingImsi, type::kInitial, 0, 300, {})).granted_s, 300U);
    EXPECT_EQ(transact(sock, ccr(ims, kPayingImsi, type::kUpdate, 1, 300, 240)).granted_s, 300U);
    transact(sock, ccr(ims, kPayingImsi, type::kTermination, 2, {}, 90));
    EXPECT_TRUE(settled(calls));
    EXPECT_EQ(remaining(calls), 390.0);
    EXPECT_EQ(remaining(supi), 100.0);

    // 450 s over CAP: 390 are left, 60 of the next 300 are paid.
    nf_test::GsmSsf msc;
    ASSERT_TRUE(msc.connect());
    msc.send_initial_dp(static_cast<std::int32_t>(kRatingGroup), kPayingImsi);
    auto answer = msc.reply();
    ASSERT_TRUE(answer.has_value());
    EXPECT_EQ(answer->granted_s, 300);
    msc.send_report(300, /*active=*/true);
    answer = msc.reply();
    ASSERT_TRUE(answer.has_value());
    EXPECT_EQ(answer->granted_s, 90) << "what was left";
    msc.send_report(390, /*active=*/true);
    answer = msc.reply();
    ASSERT_TRUE(answer.has_value());
    EXPECT_EQ(answer->granted_s, 300) << "paid";
    msc.send_final_report(450);
    ASSERT_TRUE(msc.reply().has_value());
    EXPECT_TRUE(settled(calls));
    EXPECT_TRUE(settled(supi));
    EXPECT_EQ(remaining(calls), 0.0);
    EXPECT_NEAR(remaining(supi), 100.0 - 0.2, 0.001);

    // 1.25 MB over Gy: 0.25 MB more than one grant, and still included.
    const std::string lte = "pgw.epc.example;included;" + run;
    transact(sock, ccr(lte, kPayingImsi, type::kInitial, 0, 1000000, {}, true));
    EXPECT_EQ(remaining(data), 500000.0);
    transact(sock, ccr(lte, kPayingImsi, type::kUpdate, 1, 1000000, 1000000, true));
    transact(sock, ccr(lte, kPayingImsi, type::kTermination, 2, {}, 250000, true));
    EXPECT_TRUE(settled(data));
    EXPECT_EQ(remaining(data), 250000.0);
    EXPECT_NEAR(remaining(supi), 100.0 - 0.2, 0.001);

    // Later tests charge this customer by the products for everybody.
    pqxx::connection c(conninfo());
    pqxx::work t(c);
    t.exec("DELETE FROM subscriber_mgmt.product_subscription WHERE id = $1",
           pqxx::params{purchase});
    t.commit();
}
