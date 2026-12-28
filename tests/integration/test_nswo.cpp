// ADR-0912: a phone joins a WLAN with its SIM (TS 33.501 annex S.3.2), with a real NRF, UDR, UDM,
// AUSF and NSWOF. The test is the WLAN access network, on Diameter with TLS, and the phone.

#include "sbi_core/http2_client.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/write.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>
#include <thread>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"
#include "aka_crypto/milenage.hpp"
#include "spawn_guard.hpp"
#include "swa.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using nswof::Bytes;
using nswof::Message;
using namespace std::chrono_literals;
namespace eap = aka_crypto::eap;
namespace result = nswof::result;

constexpr const char* kWlan = "wlan.example.com";

diameter_core::Avp avp(std::uint32_t code, Bytes data) {
    diameter_core::Avp out;
    out.code = code;
    out.flags = diameter_core::AvpFlag::kMandatory;
    out.data = std::move(data);
    return out;
}
diameter_core::Avp avp(std::uint32_t code, const std::string& text) {
    return avp(code, Bytes(text.begin(), text.end()));
}

class Wlan {
public:
    explicit Wlan(const std::string& certificate) : stream_(ioc_, context(certificate)) {
        stream_.lowest_layer().connect({boost::asio::ip::make_address("127.0.0.1"), 5658});
        stream_.handshake(boost::asio::ssl::stream_base::client);
    }
    std::uint32_t open(const std::string& host) {
        const auto cea = ask(257,
                             0,
                             {avp(264, host),
                              avp(296, std::string("example.com")),
                              avp(258, diameter_core::encode_unsigned32(16777250))});
        return cea.number(268).value_or(0);
    }
    Message login(const std::string& session, const Bytes& packet) {
        return ask(268,
                   16777250,
                   {avp(263, session),
                    avp(258, diameter_core::encode_unsigned32(16777250)),
                    avp(264, std::string(kWlan)),
                    avp(296, std::string("example.com")),
                    avp(283, std::string("5gc-nswo.mnc070.mcc999.3gppnetwork.org")),
                    avp(274, diameter_core::encode_unsigned32(3)),
                    avp(462, packet),
                    avp(31, std::string("02-00-00-00-00-01"))});
    }

private:
    boost::asio::ssl::context& context(const std::string& certificate) {
        const std::string dir = std::string(CERTS_DIR) + "/" + certificate;
        tls_.use_certificate_chain_file(dir + "/cert.pem");
        tls_.use_private_key_file(dir + "/key.pem", boost::asio::ssl::context::pem);
        tls_.load_verify_file(CERTS_DIR "/ca/ca.crt");
        tls_.set_verify_mode(boost::asio::ssl::verify_peer);
        return tls_;
    }
    Message
    ask(std::uint32_t command, std::uint32_t application, std::vector<diameter_core::Avp> avps) {
        Message out;
        out.header.flags = diameter_core::CommandFlag::kRequest;
        out.header.command_code = command;
        out.header.application_id = application;
        out.header.hop_by_hop_id = ++id_;
        out.avps = std::move(avps);
        boost::asio::write(stream_, boost::asio::buffer(nswof::encode(out)));
        Bytes bytes(20);
        boost::asio::read(stream_, boost::asio::buffer(bytes));
        const auto length = static_cast<std::size_t>(bytes[2]) << 8 | bytes[3];
        bytes.resize(length);
        boost::asio::read(stream_, boost::asio::buffer(&bytes[20], length - 20));
        auto got = nswof::decode(bytes);
        EXPECT_TRUE(got.has_value());
        EXPECT_EQ(got.value_or(Message{}).header.hop_by_hop_id, id_);
        return got.value_or(Message{});
    }
    boost::asio::io_context ioc_;
    boost::asio::ssl::context tls_{boost::asio::ssl::context::tls_client};
    boost::asio::ssl::stream<boost::asio::ip::tcp::socket> stream_;
    std::uint32_t id_ = 0;
};

Bytes packet_of(const Message& message) {
    const auto text = message.text(462);
    return {text.begin(), text.end()};
}

struct Phone {
    std::string imsi;
    aka_crypto::Key128 k = *aka_crypto::from_hex<16>("465b5ce8b199b49faa5f0a2ee238a6bc");
    aka_crypto::Key128 opc =
        aka_crypto::derive_opc(k, *aka_crypto::from_hex<16>("cdc202d5123e20f62b6d676ac72cb318"));
    Bytes msk;

    [[nodiscard]] Bytes identity() const {
        const std::string nai =
            "type0.rid0.schid0.userid" + imsi.substr(5) + "@5gc-nswo.mnc070.mcc999.3gppnetwork.org";
        Bytes out{2, 1, 0, static_cast<std::uint8_t>(5 + nai.size()), 1};
        out.insert(out.end(), nai.begin(), nai.end());
        return out;
    }
    // Checks the network and answers its challenge; TS 33.501 S.3.2 step 11.
    Bytes answer(const Bytes& challenge) {
        const auto got = eap::parse_challenge_request(challenge);
        EXPECT_TRUE(got.has_value());
        if (!got.has_value()) {
            return {};
        }
        EXPECT_EQ(got->kdf_input, "5G:NSWO");
        const auto out = aka_crypto::f2345(opc, k, got->rand);
        aka_crypto::Sqn sqn{};
        aka_crypto::Sqn concealed{};
        for (std::size_t i = 0; i < 6; ++i) {
            concealed[i] = got->autn[i];
            sqn[i] = concealed[i] ^ out.ak[i];
        }
        const auto mac = aka_crypto::f1(opc, k, got->rand, sqn, {got->autn[6], got->autn[7]});
        EXPECT_TRUE(std::equal(mac.begin(), mac.end(), got->autn.begin() + 8));
        const auto prime = aka_crypto::derive_ck_ik_prime(out.ck, out.ik, "5G:NSWO", concealed);
        const auto keys = eap::derive_keys(prime.first, prime.second, "imsi-" + imsi);
        EXPECT_TRUE(eap::verify_mac(challenge, keys.k_aut));
        msk.assign(keys.msk.begin(), keys.msk.end());
        return eap::build_challenge_response(
            challenge.at(1), {out.res.begin(), out.res.end()}, keys.k_aut);
    }
};

class Nswo : public ::testing::Test {
protected:
    struct NswofConfig {
        std::string path = ::testing::TempDir() + "nswof.json";
        NswofConfig() {
            auto config = json::parse(std::ifstream(CONFIG_DIR "/nswof.json"));
            config["wlan_peers"] = json::array({kWlan});
            std::ofstream(path) << config.dump();
            ::setenv("NSWOF_CONFIG_FILE", path.c_str(), 1);
        }
        ~NswofConfig() {
            ::unsetenv("NSWOF_CONFIG_FILE");
            std::remove(path.c_str());
        }
        NswofConfig(const NswofConfig&) = delete;
        NswofConfig& operator=(const NswofConfig&) = delete;
    } config;

    void SetUp() override {
        for (const unsigned short port : {7777, 7781, 7780, 7782, 5658}) {
            ASSERT_TRUE(nf_test::wait_tcp_listening(port)) << port;
        }
        ASSERT_TRUE(nf_test::wait_registered("UDM", "nudm-ueau"));
        allow(true); // of an earlier run, and waits for the UDR
    }
    // nswoAllowed of the first subscriber, as the operator sets it at the UDR.
    void allow(bool on) {
        for (int i = 0; i < 100; ++i) {
            sbi_core::http2::ClientRequest req;
            req.method = "PATCH";
            req.url = "https://127.0.0.1:7781/nudr-dr/v2/subscription-data/imsi-999700000000001/"
                      "authentication-data/authentication-subscription";
            req.headers.emplace("content-type", "application/json-patch+json");
            req.headers.emplace("authorization", "Bearer " + token("nudr-dr", "UDR"));
            req.body =
                json::array({json{{"op", "add"}, {"path", "/nswoAllowed"}, {"value", on}}}).dump();
            if (auto r = af_.send(req); r && (r->status == 200 || r->status == 204)) {
                return;
            }
            std::this_thread::sleep_for(100ms);
        }
        FAIL() << "the UDR takes no change";
    }
    std::string token(const std::string& scope, const std::string& nf) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7777/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" +
                   std::string(nf_test::kTestAfInstanceId) + "&scope=" + scope +
                   "&targetNfType=" + nf;
        const auto r = nf_test::send_token_request(req);
        return r && r->status == 200 ? json::parse(r->body).value("access_token", "") : "";
    }
    // The first answer that is not for want of a function that still starts.
    static Message begin(Wlan& wlan, const Phone& phone, const std::string& session) {
        Message got;
        for (int i = 0; i < 100; ++i) {
            got = wlan.login(session, phone.identity());
            if (got.number(268) != result::kUnableToComply) {
                break;
            }
            std::this_thread::sleep_for(100ms);
        }
        return got;
    }

    sbi_core::http2::Client& af_ = nf_test::test_af_client();
    nf_test::SpawnedProcess nrf_{NRF_PATH};
    nf_test::SpawnedProcess udr_{UDR_PATH};
    nf_test::SpawnedProcess udm_{UDM_PATH};
    nf_test::SpawnedProcess ausf_{AUSF_PATH};
    nf_test::SpawnedProcess nswof_{NSWOF_PATH};
};

TEST_F(Nswo, APhoneJoinsAWlanWithItsSim) {
    Wlan wlan(kWlan);
    ASSERT_EQ(wlan.open(kWlan), result::kSuccess);
    // The first uses 5G-AKA for 5G, the second EAP-AKA': on a WLAN both use EAP-AKA'.
    for (const char* imsi : {"999700000000001", "999700000000002"}) {
        SCOPED_TRACE(imsi);
        Phone phone{.imsi = imsi, .msk = {}};
        const auto session = std::string(kWlan) + ";1;" + imsi[14];
        const auto challenge = begin(wlan, phone, session);
        ASSERT_EQ(challenge.number(268), result::kMultiRoundAuth);
        EXPECT_TRUE(challenge.text(464).empty());
        const auto response = phone.answer(packet_of(challenge));
        const auto done = wlan.login(session, response);
        ASSERT_EQ(done.number(268), result::kSuccess);
        EXPECT_EQ(packet_of(done).at(0), 3) << "EAP-Success";
        const auto key = done.text(464);
        EXPECT_EQ(Bytes(key.begin(), key.end()), phone.msk) << "both sides have the same key";
        for (const auto& one : done.avps) {
            EXPECT_EQ(std::string(one.data.begin(), one.data.end()).find(imsi), std::string::npos)
                << "the WLAN does not learn who it is, AVP " << one.code;
        }
        EXPECT_EQ(wlan.login(session, response).number(268), result::kUnknownSession);
    }
}

TEST_F(Nswo, WhoMayNotGetsNoKey) {
    Wlan wlan(kWlan);
    ASSERT_EQ(wlan.open(kWlan), result::kSuccess);
    Phone phone{.imsi = "999700000000001", .msk = {}};
    ASSERT_EQ(begin(wlan, phone, "a").number(268), result::kMultiRoundAuth);

    // A wrong answer.
    const auto challenge = wlan.login("b", phone.identity());
    auto wrong = phone.answer(packet_of(challenge));
    wrong.back() ^= 1;
    const auto refused = wlan.login("b", wrong);
    EXPECT_EQ(refused.number(268), result::kAuthenticationRejected);
    EXPECT_EQ(packet_of(refused).at(0), 4) << "EAP-Failure";
    EXPECT_TRUE(refused.text(464).empty());

    // Nobody we know, and one whose subscription does not have it.
    const Phone nobody{.imsi = "999700000009999", .msk = {}};
    EXPECT_EQ(wlan.login("c", nobody.identity()).number(268), result::kAuthenticationRejected);
    allow(false);
    EXPECT_EQ(wlan.login("d", phone.identity()).number(268), result::kAuthenticationRejected);
    allow(true);
    EXPECT_EQ(wlan.login("e", phone.identity()).number(268), result::kMultiRoundAuth);

    // A peer with the certificate of someone else.
    Wlan thief("hello-nf");
    EXPECT_EQ(thief.open(kWlan), result::kUnknownPeer);

    // TS 33.501 S.3.2 step 5: the indication and the name of the network belong together.
    for (const auto& [name, nswo] :
         {std::pair{"5G:NSWO", false}, std::pair{"5G:mnc070.mcc999.3gppnetwork.org", true}}) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7782/nausf-auth/v1/ue-authentications";
        req.headers.emplace("content-type", "application/json");
        req.headers.emplace("authorization", "Bearer " + token("nausf-auth", "AUSF"));
        req.body = json{
            {"supiOrSuci", "imsi-999700000000001"},
            {"servingNetworkName", name},
            {"nswoInd",
             nswo}}.dump();
        const auto resp = af_.send(req);
        ASSERT_TRUE(resp.has_value()) << resp.error();
        EXPECT_EQ(resp->status, 400) << name;
    }
}

TEST_F(Nswo, ASimThatIsOutOfStepComesIntoStep) {
    Wlan wlan(kWlan);
    ASSERT_EQ(wlan.open(kWlan), result::kSuccess);
    Phone phone{.imsi = "999700000000001", .msk = {}};
    const auto first = packet_of(begin(wlan, phone, "s"));
    const auto got = eap::parse_challenge_request(first);
    ASSERT_TRUE(got.has_value());
    const auto ak = aka_crypto::f2345(phone.opc, phone.k, got->rand).ak;
    aka_crypto::Sqn ahead{};
    for (std::size_t i = 0; i < 6; ++i) {
        ahead[i] = got->autn[i] ^ ak[i];
    }
    ahead[3] = static_cast<std::uint8_t>(ahead[3] + 1);
    const auto star = aka_crypto::f5_star(phone.opc, phone.k, got->rand);
    const auto mac = aka_crypto::f1_star(phone.opc, phone.k, got->rand, ahead);
    // RFC 4187 9.6: EAP-Response/AKA'-Synchronization-Failure with AT_AUTS (4).
    Bytes failure{2, first.at(1), 0, 24, 50, 4, 0, 0, 4, 4};
    for (std::size_t i = 0; i < 6; ++i) {
        failure.push_back(ahead[i] ^ star[i]);
    }
    failure.insert(failure.end(), mac.begin(), mac.end());
    const auto again = wlan.login("s", failure);
    ASSERT_EQ(again.number(268), result::kMultiRoundAuth);
    EXPECT_NE(packet_of(again), first);
    const auto done = wlan.login("s", phone.answer(packet_of(again)));
    EXPECT_EQ(done.number(268), result::kSuccess);
}

} // namespace
