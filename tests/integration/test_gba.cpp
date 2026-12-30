// ADR-0911: GBA end to end through real processes. The test is the UE: it bootstraps on Ub with the
// SIM's key, over HTTP/1.1, and then signs in to the operator's application with the key that it
// derived itself. N65 with a subscriber of the HSS, N68 with one of the UDM, N66 by the
// application, N67 with the application's certificate.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http_digest.hpp"
#include "sbi_core/impi.hpp"

#include <boost/asio/connect.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <pqxx/pqxx>
#include <thread>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"
#include "aka_crypto/milenage.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
namespace digests = sbi_core::http_digest;
using digests::Hash;

constexpr const char* kFqdn = "self-care.operator.test";
constexpr const char* kTarget = "/tmf-api/prepayBalanceManagement/v4/bucket";
constexpr const char* kBsf = "bsf.mnc070.mcc999.pub.3gppnetwork.org";
constexpr const char* kNbsp = "https://127.0.0.1:7837/nbsp-gba/v1";

sbi_core::http2::Client client_as(const std::string& name) {
    return sbi_core::http2::Client(sbi_core::http2::TlsConfig{
        .cert_path = std::string(CERTS_DIR) + "/" + name + "/cert.pem",
        .key_path = std::string(CERTS_DIR) + "/" + name + "/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
}

std::string token(const std::string& scope, const std::string& nf) {
    for (int i = 0; i < 100; ++i) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7777/oauth2/token";
        req.headers.emplace("content-type", "application/x-www-form-urlencoded");
        req.body = "grant_type=client_credentials&nfInstanceId=" +
                   std::string(nf_test::kTestAfInstanceId) + "&scope=" + scope +
                   "&targetNfType=" + nf;
        if (auto r = nf_test::send_token_request(req); r && r->status == 200) {
            return json::parse(r->body).at("access_token").get<std::string>();
        }
        std::this_thread::sleep_for(100ms);
    }
    return "";
}

struct UbAnswer {
    int status = 0;
    std::map<std::string, std::string> digest; // WWW-Authenticate
    std::string info;                          // Authentication-Info
    std::string body;
};

// One request of a UE, on a connection of its own.
UbAnswer ub(const std::string& authorization) {
    namespace http = boost::beast::http;
    boost::asio::io_context ioc;
    boost::beast::tcp_stream stream(ioc);
    stream.connect({boost::asio::ip::make_address("127.0.0.1"), 7838});
    http::request<http::empty_body> req{http::verb::get, "/", 11};
    req.set(http::field::host, kBsf);
    req.set(http::field::user_agent, "phone 3gpp-gba-tmpi");
    req.set(http::field::authorization, authorization);
    http::write(stream, req);
    boost::beast::flat_buffer buffer;
    http::response<http::string_body> resp;
    http::read(stream, buffer, resp);
    return {.status = static_cast<int>(resp.result_int()),
            .digest = digests::parse(std::string(resp[http::field::www_authenticate]))
                          .value_or(std::map<std::string, std::string>{}),
            .info = std::string(resp["Authentication-Info"]),
            .body = resp.body()};
}

// The SIM of the lab's test subscribers and what a phone does with it.
struct Phone {
    std::string impi;
    aka_crypto::Key128 k = *aka_crypto::from_hex<16>("465b5ce8b199b49faa5f0a2ee238a6bc");
    aka_crypto::Key128 opc =
        aka_crypto::derive_opc(k, *aka_crypto::from_hex<16>("cdc202d5123e20f62b6d676ac72cb318"));
    aka_crypto::Key128 rand{};
    std::vector<std::uint8_t> ks;
    std::string b_tid;
    std::map<std::string, std::string> digest;
    std::string res;

    [[nodiscard]] UbAnswer first() const {
        return ub("Digest username=\"" + impi + "\", realm=\"" + kBsf +
                  R"(", nonce="", uri="/", response="")");
    }
    // The answer to `challenge`; with `sqn` as one whose SIM is out of step.
    UbAnswer answer(const UbAnswer& challenge, const std::optional<aka_crypto::Sqn>& sqn = {}) {
        const auto nonce = *aka_crypto::eap::base64_decode(challenge.digest.at("nonce"));
        std::copy_n(nonce.begin(), 16, rand.begin());
        const auto out = aka_crypto::f2345(opc, k, rand);
        // The network is genuine: the MAC of AUTN.
        aka_crypto::Sqn sqn_he{};
        for (std::size_t i = 0; i < 6; ++i) {
            sqn_he[i] = nonce[16 + i] ^ out.ak[i];
        }
        const auto mac = aka_crypto::f1(opc, k, rand, sqn_he, {nonce[22], nonce[23]});
        EXPECT_TRUE(std::equal(mac.begin(), mac.end(), nonce.begin() + 24));
        ks.assign(out.ck.begin(), out.ck.end());
        ks.insert(ks.end(), out.ik.begin(), out.ik.end());
        res.assign(out.res.begin(), out.res.end());
        std::string auts;
        if (sqn.has_value()) {
            const auto ak = aka_crypto::f5_star(opc, k, rand);
            const auto mac_s = aka_crypto::f1_star(opc, k, rand, *sqn);
            std::vector<std::uint8_t> value;
            for (std::size_t i = 0; i < 6; ++i) {
                value.push_back((*sqn)[i] ^ ak[i]);
            }
            value.insert(value.end(), mac_s.begin(), mac_s.end());
            auts = ", auts=\"" + aka_crypto::eap::base64_encode(value) + "\"";
            res.clear();
        }
        digest = challenge.digest;
        digest["username"] = impi;
        digest["uri"] = "/";
        digest["nc"] = "00000001";
        digest["cnonce"] = "6629fae49393a053";
        std::string text = "Digest qop=auth-int, algorithm=AKAv1-MD5, nc=00000001" + auts;
        for (const char* name : {"username", "realm", "nonce", "uri", "cnonce", "opaque"}) {
            text += std::string(", ") + name + "=" + digests::quoted(digest[name]);
        }
        return ub(text + ", response=\"" + digests::response(Hash::kMd5, digest, res, "GET", "") +
                  "\"");
    }
    bool bootstrap() {
        const auto done = answer(first());
        const auto at = done.body.find("<btid>");
        if (done.status != 200 || at == std::string::npos) {
            ADD_FAILURE() << done.status << " " << done.body;
            return false;
        }
        EXPECT_EQ(digests::parse("Digest " + done.info)->at("rspauth"),
                  digests::response(Hash::kMd5, digest, res, "", done.body));
        b_tid = done.body.substr(at + 6, done.body.find('<', at + 6) - at - 6);
        return true;
    }
    // TS 33.220 B.3, in Base64 as TS 24.109 5.2.2.1 wants it.
    [[nodiscard]] std::string password(const std::string& protocol_hex) const {
        std::vector<std::uint8_t> naf(kFqdn, kFqdn + std::string(kFqdn).size());
        const auto protocol = *aka_crypto::from_hex(protocol_hex);
        naf.insert(naf.end(), protocol.begin(), protocol.end());
        return aka_crypto::eap::base64_encode(derive(naf));
    }
    [[nodiscard]] std::vector<std::uint8_t> derive(const std::vector<std::uint8_t>& naf) const {
        const std::string label = "gba-me";
        const auto key = aka_crypto::generic_kdf(ks,
                                                 0x01,
                                                 {{label.begin(), label.end()},
                                                  {rand.begin(), rand.end()},
                                                  {impi.begin(), impi.end()},
                                                  naf});
        return {key.begin(), key.end()};
    }
    // Takes the GBA Push Information (TS 33.223 5.3): the keys, and the P-TID, which is encrypted.
    std::string take(const std::vector<std::uint8_t>& info) {
        std::copy_n(info.begin() + 1, 16, rand.begin());
        const auto out = aka_crypto::f2345(opc, k, rand);
        ks.assign(out.ck.begin(), out.ck.end());
        ks.insert(ks.end(), out.ik.begin(), out.ik.end());
        const auto half = [&](const std::string& label) {
            const auto key = derive({label.begin(), label.end()});
            return std::vector<std::uint8_t>(key.begin() + 16, key.end());
        };
        std::size_t at = 33;   // version, RAND and AUTN
        at += 1 + info.at(at); // UICC application label
        at += 1 + info.at(at); // NAF_Id
        std::vector<std::uint8_t> clear(info.begin() + static_cast<std::ptrdiff_t>(at),
                                        info.end() - 4); // without the MAC
        const auto key = half("GPI_confidentiality");
        auto counter = half("GPI_IV");
        auto* ctx = EVP_CIPHER_CTX_new();
        for (std::size_t block = 0; block < clear.size(); block += 16) {
            std::array<std::uint8_t, 32> stream{};
            int written = 0;
            EVP_EncryptInit_ex(ctx, EVP_aes_128_ecb(), nullptr, key.data(), nullptr);
            EVP_EncryptUpdate(ctx, stream.data(), &written, counter.data(), 16);
            for (std::size_t i = 0; i < 16 && block + i < clear.size(); ++i) {
                clear[block + i] ^= stream[i];
            }
            if (++counter[15] == 0) { // 5.3.4: a counter of 16 bits
                ++counter[14];
            }
        }
        EVP_CIPHER_CTX_free(ctx);
        return {clear.begin() + 5, clear.end()}; // after the lifetime and the length
    }
};

struct App {
    sbi_core::http2::Client phone = client_as("hello-nf");
    std::map<std::string, std::string> digest;

    sbi_core::http2::ClientResponse ask(const std::string& authorization) {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = std::string("https://127.0.0.1:7833") + kTarget;
        req.headers.emplace("user-agent", "phone 3gpp-gba");
        if (!authorization.empty()) {
            req.headers.emplace("authorization", authorization);
        }
        auto resp = phone.send(req);
        EXPECT_TRUE(resp.has_value()) << resp.error();
        return resp.value_or(sbi_core::http2::ClientResponse{});
    }
    sbi_core::http2::ClientResponse sign_in(const std::string& user, const std::string& password) {
        const auto first = ask("");
        EXPECT_EQ(first.status, 401);
        const auto offered = first.headers.find("www-authenticate");
        if (offered == first.headers.end()) {
            return first;
        }
        digest = digests::parse(offered->second).value_or(digest);
        EXPECT_EQ(digest["realm"], std::string("3GPP-bootstrapping@") + kFqdn);
        digest["username"] = user;
        digest["uri"] = kTarget;
        digest["qop"] = "auth";
        digest["nc"] = "00000001";
        digest["cnonce"] = "0a4f113b";
        std::string text = "Digest algorithm=SHA-256, qop=auth, nc=00000001";
        for (const char* name : {"username", "realm", "nonce", "uri", "cnonce"}) {
            text += std::string(", ") + name + "=" + digests::quoted(digest[name]);
        }
        return ask(text + ", response=\"" +
                   digests::response(Hash::kSha256, digest, password, "GET", "") + "\"");
    }
};

class Gba : public ::testing::Test {
protected:
    void SetUp() override {
        for (const int port : {7781, 7780, 7828, 7786, 7833, 7837, 7838, 7839}) {
            ASSERT_TRUE(nf_test::wait_tcp_listening(port)) << port;
        }
        // The BSF's and the application's own tokens are there once these are.
        ASSERT_FALSE(token("nbsp-gba", "GBA_BSF").empty());
        ASSERT_FALSE(token("nhss-gba-ueau", "HSS").empty());
        ASSERT_FALSE(token("nudm-ueau", "UDM").empty());
        // The UDR listens before it is registered, and until then the UDM gets no keys from it.
        ASSERT_TRUE(nf_test::wait_until_ready(
            [] {
                Phone phone{.impi = *sbi_core::impi::from_imsi("999700000000001", 2)};
                return phone.first().status != 503;
            },
            15s));
    }
    // The application with this test ("hello-nf") as the messaging system that may push keys.
    // nf_config names the variable after the function, hyphen included.
    struct AppConfig {
        std::string path = ::testing::TempDir() + "gba-akma-af.json";
        AppConfig() {
            auto config = json::parse(std::ifstream(CONFIG_DIR "/akma-af.json"));
            config["push_callers"] = json::array({"hello-nf"});
            std::ofstream(path) << config.dump();
            ::setenv("AKMA-AF_CONFIG_FILE", path.c_str(), 1);
        }
        ~AppConfig() {
            ::unsetenv("AKMA-AF_CONFIG_FILE");
            std::remove(path.c_str());
        }
        AppConfig(const AppConfig&) = delete;
        AppConfig& operator=(const AppConfig&) = delete;
    } app_config;
    nf_test::SpawnedProcess nrf{NRF_PATH};
    nf_test::SpawnedProcess udr{UDR_PATH};
    nf_test::SpawnedProcess udm{UDM_PATH};
    nf_test::SpawnedProcess hss{HSS_PATH};
    nf_test::SpawnedProcess balance{BALANCE_MANAGEMENT_PATH};
    nf_test::SpawnedProcess bsf{GBA_BSF_PATH};
    nf_test::SpawnedProcess app{AKMA_AF_PATH};
};

TEST_F(Gba, APhoneSignsInToAnApplicationWithItsSim) {
    const char* const url = std::getenv("TEST_BALANCE_POSTGRES_URL");
    pqxx::connection db(url != nullptr ? url : "postgresql://postgres@127.0.0.1:5434/charging");
    const auto sql = [&](const char* text) {
        pqxx::work t(db);
        t.exec(text);
        t.commit();
    };
    constexpr const char* kClear = "DELETE FROM balance_mgmt.bucket WHERE id LIKE 'adr0911-%'";
    sql(kClear);
    sql("INSERT INTO balance_mgmt.bucket (id, name, is_shared, remaining_value_amount, "
        "remaining_value_unit) VALUES ('adr0911-udm', 'U', false, 12.5, 'EUR'), "
        "('adr0911-hss', 'H', false, 7, 'EUR')");
    sql("INSERT INTO balance_mgmt.bucket_logical_resource (bucket_id, resource_id) VALUES "
        "('adr0911-udm', 'imsi-999700000000001'), ('adr0911-hss', 'imsi-999700000000101')");

    // TLS_AES_256_GCM_SHA384 on the connection to the application (TS 33.220 H.3).
    constexpr const char* kProtocol = "0100011302";
    // The first is a subscriber of the UDM only (N68), the second one of the HSS (N65).
    for (const auto& [imsi, bucket] : {std::pair{"999700000000001", "adr0911-udm"},
                                       std::pair{"999700000000101", "adr0911-hss"}}) {
        SCOPED_TRACE(imsi);
        Phone phone{.impi = *sbi_core::impi::from_imsi(imsi, 2)};
        ASSERT_TRUE(phone.bootstrap());
        App self_care;
        EXPECT_EQ(self_care.sign_in(phone.b_tid, "a guess").status, 401);
        const auto got = self_care.sign_in(phone.b_tid, phone.password(kProtocol));
        ASSERT_EQ(got.status, 200) << got.body;
        EXPECT_NE(got.body.find(bucket), std::string::npos) << got.body;
        EXPECT_EQ(json::parse(got.body).size(), 1U) << got.body;

        // A key that the BSF does not have (any more): the phone shall bootstrap again.
        const auto old = self_care.sign_in("AAAA@" + std::string(kBsf), "x");
        EXPECT_EQ(old.status, 401);
        EXPECT_TRUE(old.headers.contains("www-authenticate"));
    }
    sql(kClear);
}

TEST_F(Gba, ASimThatIsOutOfStepComesIntoStep) {
    for (const char* imsi : {"999700000000001", "999700000000101"}) {
        SCOPED_TRACE(imsi);
        Phone phone{.impi = *sbi_core::impi::from_imsi(imsi, 2)};
        // A little ahead of the network, or the SIM of the other tests would be too far.
        const auto challenge = phone.first();
        ASSERT_EQ(challenge.status, 401);
        const auto nonce = *aka_crypto::eap::base64_decode(challenge.digest.at("nonce"));
        aka_crypto::Key128 rand{};
        std::copy_n(nonce.begin(), 16, rand.begin());
        const auto ak = aka_crypto::f2345(phone.opc, phone.k, rand).ak;
        aka_crypto::Sqn ahead{};
        for (std::size_t i = 0; i < 6; ++i) {
            ahead[i] = nonce[16 + i] ^ ak[i];
        }
        ahead[3] = static_cast<std::uint8_t>(ahead[3] + 1);
        const auto next = phone.answer(challenge, ahead);
        ASSERT_EQ(next.status, 401) << next.body;
        EXPECT_NE(next.digest.at("nonce"), challenge.digest.at("nonce"));
        EXPECT_EQ(phone.answer(next).status, 200);
    }
}

TEST_F(Gba, AnApplicationPushesAKeyAndOthersGetNothing) {
    auto push_naf = client_as("akma-af");
    const auto bearer = token("nbsp-gba", "GBA_BSF");
    const auto ask = [&](sbi_core::http2::Client& client, const std::string& with, json body) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string(kNbsp) + "/push-info-retrieval";
        req.headers.emplace("content-type", "application/json");
        if (!with.empty()) {
            req.headers.emplace("authorization", "Bearer " + with);
        }
        req.body = body.dump();
        auto resp = client.send(req);
        EXPECT_TRUE(resp.has_value()) << resp.error();
        return resp.value_or(sbi_core::http2::ClientResponse{});
    };
    const auto tomorrow =
        std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now() + 24h);
    const json body{{"ueId", "9997000000101"},
                    {"ueIdType", "PUBLIC"},
                    {"uiccAppLabel", ""},
                    {"nafId", {{"nafFqdn", kFqdn}, {"uaSecProtId", "0100000005"}}},
                    {"ptId", "ptid-1"},
                    {"uiccOrMe", "GBA_ME"},
                    {"privateIdRequest", true},
                    {"gsIds", {0}},
                    {"requestedLifeTime", std::format("{:%FT%TZ}", tomorrow)}};
    const auto resp = ask(push_naf, bearer, body);
    ASSERT_EQ(resp.status, 200) << resp.body;
    const auto got = json::parse(resp.body);

    // The phone derives the same key from RAND in the push information.
    Phone phone{.impi = got.at("impi").get<std::string>()};
    EXPECT_EQ(phone.impi, "999700000000101@ims.mnc070.mcc999.3gppnetwork.org");
    const auto info = *aka_crypto::from_hex(got.at("gbaPushInfo").get<std::string>());
    ASSERT_GT(info.size(), 33U);
    EXPECT_EQ(info[0], 0x10);
    EXPECT_EQ(phone.take(info), "ptid-1");
    const auto key = *aka_crypto::from_hex(got.at("meKeyMaterial").get<std::string>());
    EXPECT_EQ(aka_crypto::eap::base64_encode(key), phone.password("0100000005"));
    EXPECT_EQ(got.at("ussList").at(0).at("uss").at("gsId"), 0);

    EXPECT_EQ(ask(push_naf, "", body).status, 401) << "without a token";
    auto other = client_as("hello-nf");
    EXPECT_EQ(ask(other, bearer, body).status, 403) << "a NAF that nobody configured";
    auto nobody = body;
    nobody["ueId"] = "9997000000199";
    EXPECT_EQ(ask(push_naf, bearer, nobody).status, 404);
}

// TS 33.223: the phone did nothing before; what it needs comes to it.
TEST_F(Gba, APhoneSignsInWithAKeyThatWasPushedToIt) {
    App self_care;
    const auto push = [&](sbi_core::http2::Client& client, const std::string& msisdn) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7839/gba-push/v1/keys";
        req.headers.emplace("content-type", "application/json");
        req.body = json{{"msisdn", msisdn}}.dump();
        auto resp = client.send(req);
        EXPECT_TRUE(resp.has_value()) << resp.error();
        return resp.value_or(sbi_core::http2::ClientResponse{});
    };
    auto stranger = client_as("cbe");
    EXPECT_EQ(push(stranger, "9997000000101").status, 403);
    EXPECT_EQ(push(self_care.phone, "+999").status, 400);
    EXPECT_EQ(push(self_care.phone, "9997000000199").status, 404);
    const auto resp = push(self_care.phone, "9997000000101");
    ASSERT_EQ(resp.status, 200) << resp.body;

    const auto info =
        *aka_crypto::from_hex(json::parse(resp.body).at("gbaPushInfo").get<std::string>());
    Phone phone{.impi = "999700000000101@ims.mnc070.mcc999.3gppnetwork.org"};
    const auto p_tid = phone.take(info);
    EXPECT_TRUE(p_tid.starts_with("ptid-")) << p_tid;
    EXPECT_EQ(self_care.sign_in(p_tid, "a guess").status, 401);
    const auto got = self_care.sign_in(p_tid, phone.password("0100011302"));
    EXPECT_EQ(got.status, 200) << got.body;
    EXPECT_EQ(self_care.sign_in("ptid-0", phone.password("0100011302")).status, 401);
}

} // namespace
