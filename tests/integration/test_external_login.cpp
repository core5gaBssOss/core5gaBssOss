// ADR-0908, N83: the first login of a phone of a private network at the AAA server of its
// credentials holder (TS 33.501 I.2.2.2.2). The phone, its gNB and the AAA server are scripted, the
// core is real. And EAP-AKA' over the air, which takes the same way through the AMF.

#include <nlohmann/json.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"
#include "aka_crypto/milenage.hpp"
#include "aka_crypto/nas_security.hpp"
#include "ngap_test_gnb.hpp"
#include "non3gpp_gateway/radius.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;
using nlohmann::json;
namespace radius = non3gpp::radius;
using Bytes = std::vector<std::uint8_t>;

constexpr const char* kNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";
constexpr const char* kSupi = "nai-user17@example.com";
constexpr const char* kSuciOfUser = "type1.rid678.schid0.useriduser17@example.com";
constexpr const char* kAnonymousSuci = "type1.rid678.schid0.useridanonymous@example.com";
constexpr std::uint32_t kRanUeId = 1;
const Bytes kSecret{'r', 'e', 'a', 'l', 'm'};

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes with_eap(std::uint8_t message, const Bytes& eap) {
    return Bytes{0x7E, 0, message, 0x78, 0, static_cast<std::uint8_t>(eap.size())} + eap;
}
Bytes asked(const Bytes& eap) { // AUTHENTICATION REQUEST with ngKSI 0 and ABBA 0x0000
    return Bytes{0x7E, 0, 0x56, 0, 2, 0, 0, 0x78, 0, static_cast<std::uint8_t>(eap.size())} + eap;
}

// The AAA server of example.com. Its method takes two rounds; the last right answer is 0x2A.
class CredentialsHolder {
public:
    CredentialsHolder() : fd_(::socket(AF_INET, SOCK_DGRAM, 0)) {
        for (std::size_t i = 0; i < msk.size(); ++i) {
            msk[i] = static_cast<std::uint8_t>(i + 1);
        }
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(fd_, reinterpret_cast<sockaddr*>(&at), sizeof(at));
        socklen_t size = sizeof(at);
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&at), &size);
        port = ntohs(at.sin_port);
        thread_ = std::jthread([this](const std::stop_token& stop) { serve(stop); });
    }
    ~CredentialsHolder() {
        thread_.request_stop();
        thread_.join();
        ::close(fd_);
    }
    CredentialsHolder(const CredentialsHolder&) = delete;
    CredentialsHolder& operator=(const CredentialsHolder&) = delete;

    std::uint16_t port = 0;
    std::array<std::uint8_t, 64> msk{};
    std::atomic<int> logins = 0;
    void accept_as(const std::string& name) { // what the Accept says; before the login
        const std::lock_guard lock(mutex_);
        who_ = name;
    }
    std::string asked_as() { // the User-Name of the last login
        const std::lock_guard lock(mutex_);
        return asked_as_;
    }

private:
    void serve(const std::stop_token& stop) {
        const timeval wait{.tv_sec = 0, .tv_usec = 100000};
        ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
        while (!stop.stop_requested()) {
            std::array<std::uint8_t, 4096> in{};
            sockaddr_in from{};
            socklen_t size = sizeof(from);
            const auto got =
                ::recvfrom(fd_, in.data(), in.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
            const auto request =
                got > 0 ? radius::parse_request({in.data(), static_cast<std::size_t>(got)}, kSecret)
                        : std::nullopt;
            if (!request.has_value()) {
                continue;
            }
            const std::lock_guard lock(mutex_);
            radius::Answer answer;
            const auto id = request->eap.at(1);
            const auto next = static_cast<std::uint8_t>(id + 1);
            if (request->state.empty()) {
                asked_as_ = request->user_name;
                ++logins;
                answer.eap = {1, next, 0, 6, 21, 0x20};
                answer.state = {1};
            } else if (request->state.front() == 1) {
                answer.eap = {1, next, 0, 6, 21, 0x21};
                answer.state = {2};
            } else {
                const bool right = request->eap.back() == 0x2A;
                answer.code = right ? radius::kAccessAccept : radius::kAccessReject;
                answer.eap = {static_cast<std::uint8_t>(right ? 3 : 4), id, 0, 4};
                if (right) {
                    answer.recv_key = radius::View(msk).first(32);
                    answer.send_key = radius::View(msk).subspan(32);
                    answer.user_name = who_;
                }
            }
            const auto out = radius::answer(*request, answer, kSecret);
            ::sendto(fd_, out.data(), out.size(), 0, reinterpret_cast<sockaddr*>(&from), size);
        }
    }

    std::mutex mutex_;
    std::string who_;
    std::string asked_as_;
    int fd_;
    std::jthread thread_;
};

template <typename Work> void in_udr(Work work) {
    const char* env = std::getenv("UDR_DATABASE_URL");
    pqxx::connection connection(env != nullptr ? env : "postgresql://udr:udr@localhost:5437/udr");
    pqxx::work txn(connection);
    work(txn);
    txn.commit();
}

// The phone's subscription, as another test subscriber has it, while this lives.
class Subscriber {
public:
    Subscriber() {
        remove();
        in_udr([](pqxx::work& txn) {
            txn.exec("INSERT INTO udr_provisioned_data (ue_id, serving_plmn_id, am_data, "
                     "smf_sel_data, sm_data) SELECT $1, serving_plmn_id, am_data - 'gpsis', "
                     "smf_sel_data, sm_data FROM udr_provisioned_data WHERE ue_id = $2",
                     pqxx::params{kSupi, nf_test::kTestSupi});
        });
    }
    ~Subscriber() { remove(); }
    Subscriber(const Subscriber&) = delete;
    Subscriber& operator=(const Subscriber&) = delete;

private:
    static void remove() {
        in_udr([](pqxx::work& txn) {
            for (const char* table :
                 {"udr_provisioned_data", "udr_amf_context", "udr_smf_registration"}) {
                txn.exec("DELETE FROM " + std::string(table) + " WHERE ue_id = $1",
                         pqxx::params{kSupi});
            }
        });
    }
};

class ExternalLogin : public ::testing::Test {
protected:
    void begin(bool subscribed = true) {
        const auto secret = ::testing::TempDir() + "realm-secret";
        std::ofstream(secret) << std::string(kSecret.begin(), kSecret.end()) << "\n";
        auto udm_config = config("udm");
        udm_config["aaa_realms"] = json::array({"example.com"});
        auto nssaaf_config = config("nssaaf");
        nssaaf_config["slices"] = json::array();
        nssaaf_config["realms"] = json::array(
            {{{"realm", "example.com"},
              {"aaa_servers",
               json::array(
                   {{{"host", "127.0.0.1"}, {"port", holder.port}, {"secret_file", secret}}})}}});
        nssaaf_config["radius_disconnect_port"] = 0;
        nssaaf_config["radius_timeout_ms"] = 300;

        nrf.emplace(NRF_PATH);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        udr.emplace(UDR_PATH);
        udm = start("UDM", UDM_PATH, udm_config);
        ausf.emplace(AUSF_PATH);
        pcf.emplace(PCF_PATH);
        smf.emplace(SMF_PATH);
        nssaaf = start("NSSAAF", NSSAAF_PATH, nssaaf_config);
        amf.emplace(AMF_PATH);
        for (const auto& [type, scope] : {std::pair{"UDR", "nudr-dr"},
                                          std::pair{"UDM", "nudm-ueau"},
                                          std::pair{"AUSF", "nausf-auth"},
                                          std::pair{"PCF", "npcf-am-policy-control"},
                                          std::pair{"SMF", "nsmf-pdusession"},
                                          std::pair{"NSSAAF", "nnssaaf-aiw"},
                                          std::pair{"AMF", "namf-comm"}}) {
            ASSERT_TRUE(nf_test::wait_registered(type, scope)) << type;
        }
        if (subscribed) {
            subscriber.emplace(); // the UDR writes its test subscribers when it starts
        }
        ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
        ASSERT_TRUE(gnb.ng_setup(0x000908));
    }
    static json config(const std::string& nf) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + nf + ".json");
        return json::parse(in);
    }
    static std::unique_ptr<nf_test::SpawnedProcess>
    start(const std::string& name, const char* path, const json& config) {
        const auto file = ::testing::TempDir() + "realm_" + name + ".json";
        std::ofstream(file) << config.dump(2);
        const auto variable = name + "_CONFIG_FILE";
        ::setenv(variable.c_str(), file.c_str(), 1);
        auto out = std::make_unique<nf_test::SpawnedProcess>(path);
        ::unsetenv(variable.c_str());
        return out;
    }

    static Bytes registration_request(const std::string& suci) {
        Bytes out{0x7E, 0, 0x41, 0x71, 0, static_cast<std::uint8_t>(suci.size() + 1), 0x11};
        out.insert(out.end(), suci.begin(), suci.end());
        return out + Bytes{0x2E, 2, 0xE0, 0xE0};
    }
    Bytes hear() {
        NgapTestGnb::DownlinkNas dl;
        const auto pdu = gnb.receive_raw();
        if (pdu.empty() || !NgapTestGnb::extract_downlink_nas(pdu, dl)) {
            return {};
        }
        amf_ue_id = dl.amf_ue_id;
        return dl.nas_pdu;
    }
    void say(const Bytes& nas) {
        gnb.send_raw(gnb.build_uplink_nas_transport(amf_ue_id, kRanUeId, nas));
    }
    // Up to the answer to the last EAP response, which it returns.
    Bytes log_in(const std::string& suci, std::uint8_t last) {
        request = registration_request(suci);
        gnb.send_raw(gnb.build_initial_ue_message(kRanUeId, request));
        // The NSSAAF's EAP identity has the identifier 0, so the server's requests are 1 and 2.
        EXPECT_EQ(hear(), asked({1, 1, 0, 6, 21, 0x20}));
        say(with_eap(0x57, {2, 1, 0, 6, 21, 0}));
        EXPECT_EQ(hear(), asked({1, 2, 0, 6, 21, 0x21}));
        say(with_eap(0x57, {2, 2, 0, 6, 21, last}));
        return hear();
    }
    // What the phone derives: TS 33.501 I.2.2.2.2 step 17, A.6, A.7 and A.8.
    static nf_test::NasKeys keys_of(const aka_crypto::Kausf& kausf, const std::string& identity) {
        nf_test::NasKeys out;
        out.kamf = aka_crypto::derive_kamf(
            aka_crypto::derive_kseaf(kausf, kNetworkName), identity, aka_crypto::Abba{0, 0});
        out.knas_int = aka_crypto::derive_knas_int(out.kamf, 2);
        out.knas_enc = aka_crypto::derive_knas_enc(out.kamf, 2);
        return out;
    }
    nf_test::NasKeys keys_of_msk() const {
        aka_crypto::Kausf kausf{};
        std::copy_n(holder.msk.begin(), 32, kausf.begin());
        return keys_of(kausf, "user17@example.com");
    }
    // The SECURITY MODE COMMAND ends with the EAP success and the ABBA; then up to the end of the
    // registration.
    void finish(const Bytes& command, std::uint8_t eap_identifier) {
        const Bytes end{0x78, 0, 4, 3, eap_identifier, 0, 4, 0x38, 2, 0, 0};
        ASSERT_GE(command.size(), end.size() + 15);
        EXPECT_EQ(command[9], 0x5D);
        EXPECT_TRUE(std::equal(end.rbegin(), end.rend(), command.rbegin()));
        const Bytes inside(command.begin() + 6, command.end());
        const auto mac =
            aka_crypto::nas_mac(keys.knas_int, 0, keys.knas_int.nas_connection, 1, inside);
        const Bytes carried(command.begin() + 2, command.begin() + 6);
        ASSERT_EQ(carried,
                  (Bytes{static_cast<std::uint8_t>(mac >> 24),
                         static_cast<std::uint8_t>(mac >> 16),
                         static_cast<std::uint8_t>(mac >> 8),
                         static_cast<std::uint8_t>(mac)}))
            << "the phone and the network have different keys";
        say(nf_test::build_security_mode_complete(
            keys, 0, request + Bytes{0x2F, 5, 4, 1, 0, 0, 1}));
        const auto accept = nf_test::open_secured_downlink(keys, 1, hear()).value_or(Bytes{});
        ASSERT_GE(accept.size(), 3U);
        ASSERT_EQ(accept[2], 0x42) << "no REGISTRATION ACCEPT";
        say(nf_test::build_registration_complete(keys, 1));
        say(nf_test::build_pdu_session_establishment_request(keys, 2, 5, 1, "internet", 1, 1));
        const auto answer = nf_test::open_secured_downlink(keys, 2, hear()).value_or(Bytes{});
        const auto sm = nf_test::extract_dl_nas_payload_container(answer).value_or(Bytes{});
        ASSERT_GE(sm.size(), 4U);
        EXPECT_EQ(sm[3], 0xC2) << "no PDU session";
    }

    CredentialsHolder holder;
    std::optional<Subscriber> subscriber;
    std::optional<nf_test::SpawnedProcess> nrf, udr, ausf, pcf, smf, amf;
    std::unique_ptr<nf_test::SpawnedProcess> udm, nssaaf;
    NgapTestGnb gnb;
    nf_test::NasKeys keys;
    std::uint64_t amf_ue_id = 0;
    Bytes request;
};

} // namespace

TEST_F(ExternalLogin, ThePhoneRegistersAndHasASession) {
    ASSERT_NO_FATAL_FAILURE(begin());
    const auto command = log_in(kSuciOfUser, 0x2A);
    EXPECT_EQ(holder.logins, 1);
    EXPECT_EQ(holder.asked_as(), "user17@example.com");
    keys = keys_of_msk();
    finish(command, 2);
}

TEST_F(ExternalLogin, OnlyTheServerKnowsWhoAnAnonymousPhoneIs) {
    ASSERT_NO_FATAL_FAILURE(begin());
    holder.accept_as("user17@example.com");
    const auto command = log_in(kAnonymousSuci, 0x2A);
    EXPECT_EQ(holder.asked_as(), "anonymous@example.com");
    keys = keys_of_msk(); // with the SUPI the server told
    finish(command, 2);
}

TEST_F(ExternalLogin, AWrongAnswerIsRejected) {
    ASSERT_NO_FATAL_FAILURE(begin());
    EXPECT_EQ(log_in(kSuciOfUser, 0x01), with_eap(0x58, {4, 2, 0, 4}));
}

TEST_F(ExternalLogin, WhoHasNoSubscriptionHereIsRejected) {
    ASSERT_NO_FATAL_FAILURE(begin(/*subscribed=*/false));
    const Bytes reject{0x7E, 0, 0x58};
    // Known at once; the AAA server is not asked.
    gnb.send_raw(gnb.build_initial_ue_message(kRanUeId, registration_request(kSuciOfUser)));
    EXPECT_EQ(hear(), reject);
    gnb.send_raw(gnb.build_initial_ue_message(
        kRanUeId + 1, registration_request("type1.rid678.schid0.userida@example.org")));
    EXPECT_EQ(hear(), reject) << "a realm nobody has an agreement with";
    EXPECT_EQ(holder.logins, 0);
}

TEST_F(ExternalLogin, AnAnonymousPhoneWithoutSubscriptionIsRejectedAfterItsLogin) {
    ASSERT_NO_FATAL_FAILURE(begin(/*subscribed=*/false));
    holder.accept_as("user17@example.com");
    EXPECT_EQ(log_in(kAnonymousSuci, 0x2A), (Bytes{0x7E, 0, 0x58}));
}

// The seeded subscriber with EAP-AKA' (TS 33.501 6.1.3.1).
TEST_F(ExternalLogin, APhoneWithEapAkaPrimeRegisters) {
    ASSERT_NO_FATAL_FAILURE(begin());
    const std::string supi = "imsi-999700000000002";
    request = nf_test::build_registration_request(supi);
    gnb.send_raw(gnb.build_initial_ue_message(kRanUeId, request));
    const auto message = hear();
    ASSERT_GT(message.size(), 10U);
    const auto challenge =
        aka_crypto::eap::parse_challenge_request({message.begin() + 10, message.end()});
    ASSERT_TRUE(challenge.has_value());
    EXPECT_EQ(challenge->kdf_input, kNetworkName);
    // The UDR's test subscribers have the key of TS 35.207 test set 1.
    const auto k = *aka_crypto::from_hex<16>("465b5ce8b199b49faa5f0a2ee238a6bc");
    const auto op = *aka_crypto::from_hex<16>("cdc202d5123e20f62b6d676ac72cb318");
    const auto sim = aka_crypto::f2345(aka_crypto::derive_opc(k, op), k, challenge->rand);
    aka_crypto::Ak48 sqn_xor_ak{};
    std::copy_n(challenge->autn.begin(), 6, sqn_xor_ak.begin());
    const auto prime = aka_crypto::derive_ck_ik_prime(sim.ck, sim.ik, kNetworkName, sqn_xor_ak);
    const auto derived = aka_crypto::eap::derive_keys(prime.first, prime.second, supi.substr(5));
    say(with_eap(0x57,
                 aka_crypto::eap::build_challenge_response(
                     message.at(11), {sim.res.begin(), sim.res.end()}, derived.k_aut)));
    aka_crypto::Kausf kausf{};
    std::copy_n(derived.emsk.begin(), 32, kausf.begin());
    keys = keys_of(kausf, supi.substr(5));
    finish(hear(), message.at(11));
}
