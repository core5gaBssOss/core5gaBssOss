// ADR-0907, N58 and N59: a phone is authenticated for a slice by the AAA server of its owner (TS
// 23.502 4.2.9). The phone, its gNB and the AAA server are scripted, the core is real.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <netinet/in.h>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "aka_crypto/kdf.hpp"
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
constexpr const char* kGpsi = "msisdn-9997000001";
constexpr std::uint32_t kRanUeId = 1;
constexpr std::uint16_t kDisconnectPort = 13799;
const Bytes kSecret{'s', 'l', 'i', 'c', 'e'};
const Bytes kOpenSlice{4, 1, 0, 0, 1};    // as NAS has it: length, SST, SD
const Bytes kCheckedSlice{4, 1, 0, 0, 2}; // needs an authentication of its own

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes tlv(std::uint8_t iei, const Bytes& value) {
    return Bytes{iei, static_cast<std::uint8_t>(value.size())} + value;
}
bool holds(const Bytes& message, const Bytes& part) {
    return !std::ranges::search(message, part).empty();
}

// The AAA server of a slice. Its question has one right answer, 0x2A.
class SliceOwner {
public:
    SliceOwner() : fd_(::socket(AF_INET, SOCK_DGRAM, 0)) {
        auto at = address(0);
        ::bind(fd_, reinterpret_cast<sockaddr*>(&at), sizeof(at));
        socklen_t size = sizeof(at);
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&at), &size);
        port = ntohs(at.sin_port);
        thread_ = std::jthread([this](const std::stop_token& stop) { serve(stop); });
    }
    ~SliceOwner() {
        thread_.request_stop();
        thread_.join();
        ::close(fd_);
    }
    SliceOwner(const SliceOwner&) = delete;
    SliceOwner& operator=(const SliceOwner&) = delete;

    // Disconnect-Request; the code of the answer, 0 without one.
    int take_back() {
        const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        const timeval wait{.tv_sec = 20, .tv_usec = 0};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
        radius::DisconnectRequest request;
        request.identifier = 1;
        request.calling_station = calling_station;
        request.slice = radius::SliceId{.sst = 1, .sd = std::array<std::uint8_t, 3>{0, 0, 2}};
        const auto datagram = radius::disconnect_request(request, kSecret);
        const auto to = address(kDisconnectPort);
        ::sendto(fd,
                 datagram.data(),
                 datagram.size(),
                 0,
                 reinterpret_cast<const sockaddr*>(&to),
                 sizeof(to));
        std::array<std::uint8_t, 1500> answer{};
        const auto size = ::recv(fd, answer.data(), answer.size(), 0);
        ::close(fd);
        return size > 0 ? answer[0] : 0;
    }

    std::uint16_t port = 0;
    std::atomic<bool> silent = false;
    std::atomic<int> logins = 0;
    std::string calling_station; // of the last login

private:
    static sockaddr_in address(std::uint16_t port) {
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_port = htons(port);
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        return at;
    }
    void serve(const std::stop_token& stop) {
        const timeval wait{.tv_sec = 0, .tv_usec = 100000};
        ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
        while (!stop.stop_requested()) {
            std::array<std::uint8_t, 4096> in{};
            sockaddr_in from{};
            socklen_t size = sizeof(from);
            const auto got =
                ::recvfrom(fd_, in.data(), in.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
            if (got <= 0 || silent) {
                continue;
            }
            const auto request =
                radius::parse_request({in.data(), static_cast<std::size_t>(got)}, kSecret);
            if (!request.has_value()) {
                continue;
            }
            radius::Answer answer;
            const auto id = request->eap.at(1);
            if (request->state.empty()) {
                ++logins;
                calling_station = request->calling_station;
                answer.eap = {1, static_cast<std::uint8_t>(id + 1), 0, 6, 4, 9};
                answer.state = {1};
            } else {
                const bool right = request->eap.back() == 0x2A;
                answer.code = right ? radius::kAccessAccept : radius::kAccessReject;
                answer.eap = {static_cast<std::uint8_t>(right ? 3 : 4), id, 0, 4};
            }
            const auto out = radius::answer(*request, answer, kSecret);
            ::sendto(fd_, out.data(), out.size(), 0, reinterpret_cast<sockaddr*>(&from), size);
        }
    }

    int fd_;
    std::jthread thread_;
};

// The slices of the test's subscriber while it lives.
class Subscription {
public:
    explicit Subscription(const json& nssai) {
        before_ = run([&](pqxx::work& txn) {
            const auto was = txn.exec("SELECT am_data::text FROM udr_provisioned_data "
                                      "WHERE ue_id = $1",
                                      pqxx::params{nf_test::kTestSupi})
                                 .one_field()
                                 .as<std::string>();
            auto data = json::parse(was);
            data["nssai"] = nssai;
            set(txn, data.dump());
            // The provisioning writes this from the gpsis; the UDR's own test subscribers lack it.
            for (const auto& row : txn.exec("SELECT data::text FROM udr_identity_data "
                                            "WHERE ue_id = $1",
                                            pqxx::params{kGpsi})) {
                identity_before_ = row[0].as<std::string>();
            }
            set_identity(txn, json{{"supiList", json::array({nf_test::kTestSupi})}}.dump());
            return was;
        });
    }
    ~Subscription() {
        run([&](pqxx::work& txn) {
            set(txn, before_);
            if (identity_before_.has_value()) {
                set_identity(txn, *identity_before_);
            } else {
                txn.exec("DELETE FROM udr_identity_data WHERE ue_id = $1", pqxx::params{kGpsi});
            }
            return std::string();
        });
    }
    Subscription(const Subscription&) = delete;
    Subscription& operator=(const Subscription&) = delete;

private:
    static void set(pqxx::work& txn, const std::string& data) {
        txn.exec("UPDATE udr_provisioned_data SET am_data = $2::jsonb WHERE ue_id = $1",
                 pqxx::params{nf_test::kTestSupi, data});
    }
    static void set_identity(pqxx::work& txn, const std::string& data) {
        txn.exec("INSERT INTO udr_identity_data (ue_id, data) VALUES ($1, $2::jsonb) "
                 "ON CONFLICT (ue_id) DO UPDATE SET data = EXCLUDED.data",
                 pqxx::params{kGpsi, data});
    }
    template <typename Work> static std::string run(Work work) {
        const char* env = std::getenv("UDR_DATABASE_URL");
        pqxx::connection connection(env != nullptr ? env
                                                   : "postgresql://udr:udr@localhost:5437/udr");
        pqxx::work txn(connection);
        auto out = work(txn);
        txn.commit();
        return out;
    }
    std::string before_;
    std::optional<std::string> identity_before_;
};

json snssai(const char* sd) {
    return {{"sst", 1}, {"sd", sd}};
}
// The open slice for everyone, the other one after a check.
json both_slices() {
    return {{"defaultSingleNssais", json::array({snssai("000001")})},
            {"singleNssais", json::array({snssai("000002")})},
            {"additionalSnssaiData", {{"1-000002", {{"requiredAuthnAuthz", true}}}}}};
}
json checked_slice_only() {
    return {{"defaultSingleNssais", json::array({snssai("000002")})},
            {"additionalSnssaiData", {{"1-000002", {{"requiredAuthnAuthz", true}}}}}};
}

sbi_core::http2::Client make_client() {
    return sbi_core::http2::Client({.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                    .key_path = CERTS_DIR "/hello-nf/key.pem",
                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                    .verify = {}});
}

class SliceAuthentication : public ::testing::Test {
protected:
    void begin(const json& nssai, const json& timers = json::object()) {
        const auto secret = ::testing::TempDir() + "slice-secret";
        std::ofstream(secret) << std::string(kSecret.begin(), kSecret.end()) << "\n";

        auto amf_config = config("amf");
        amf_config["supported_slices"] = json::array({snssai("000001"), snssai("000002")});
        amf_config["slice_authentication"]["enabled"] = true;
        amf_config["slice_authentication"].update(timers);
        auto nssaaf_config = config("nssaaf");
        nssaaf_config["slices"] = json::array(
            {{{"sst", 1},
              {"sd", "000002"},
              {"aaa_servers",
               json::array(
                   {{{"host", "127.0.0.1"}, {"port", owner.port}, {"secret_file", secret}}})}}});
        nssaaf_config["radius_disconnect_port"] = kDisconnectPort;
        nssaaf_config["radius_timeout_ms"] = 300;

        nrf.emplace(NRF_PATH);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        udr.emplace(UDR_PATH);
        udm.emplace(UDM_PATH);
        ausf.emplace(AUSF_PATH);
        pcf.emplace(PCF_PATH);
        smf.emplace(SMF_PATH);
        nssaaf = start("NSSAAF", NSSAAF_PATH, nssaaf_config);
        amf = start("AMF", AMF_PATH, amf_config);
        for (const auto& [type, scope] : {std::pair{"UDR", "nudr-dr"},
                                          std::pair{"UDM", "nudm-ueau"},
                                          std::pair{"AUSF", "nausf-auth"},
                                          std::pair{"PCF", "npcf-am-policy-control"},
                                          std::pair{"SMF", "nsmf-pdusession"},
                                          std::pair{"NSSAAF", "nnssaaf-nssaa"},
                                          std::pair{"AMF", "namf-comm"}}) {
            ASSERT_TRUE(nf_test::wait_registered(type, scope)) << type;
        }
        subscription.emplace(nssai); // the UDR writes its test subscribers when it starts
        ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
        ASSERT_TRUE(gnb.ng_setup(0x000907));
    }

    static json config(const std::string& nf) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + nf + ".json");
        return json::parse(in);
    }
    static std::unique_ptr<nf_test::SpawnedProcess>
    start(const std::string& name, const char* path, const json& config) {
        const auto file = ::testing::TempDir() + "slices_" + name + ".json";
        std::ofstream(file) << config.dump(2);
        const auto variable = name + "_CONFIG_FILE";
        ::setenv(variable.c_str(), file.c_str(), 1);
        auto out = std::make_unique<nf_test::SpawnedProcess>(path);
        ::unsetenv(variable.c_str());
        return out;
    }

    // Up to the REGISTRATION ACCEPT, which it returns.
    Bytes register_phone(const Bytes& requested, bool supports_the_check = true) {
        const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
        gnb.send_raw(gnb.build_initial_ue_message(kRanUeId, request));
        NgapTestGnb::DownlinkNas dl;
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
        amf_ue_id = dl.amf_ue_id;
        const auto challenge = nf_test::parse_authentication_request(dl.nas_pdu);
        if (!challenge.has_value()) {
            ADD_FAILURE() << "no AUTHENTICATION REQUEST";
            return {};
        }
        const auto res = nf_test::compute_res_star(*challenge, kNetworkName);
        send_plain(nf_test::build_authentication_response(res.value()));
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
        keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kNetworkName);
        auto whole = request;
        whole = whole + Bytes{0x10, 2, 0, static_cast<std::uint8_t>(supports_the_check ? 0x40 : 0)};
        if (!requested.empty()) {
            whole = whole + tlv(0x2F, requested);
        }
        send_plain(nf_test::build_security_mode_complete(keys, 0, whole));
        const auto pdu = gnb.receive_raw();
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(pdu, dl));
        has_context = dl.from_initial_context_setup;
        const auto accept = nf_test::open_secured_downlink(keys, 1, dl.nas_pdu);
        if (!accept.has_value()) {
            ADD_FAILURE() << "no protected answer";
            return {};
        }
        if (accept->at(2) == 0x42) {
            guti = nf_test::extract_guti_from_registration_accept(*accept).value();
            say({0x7E, 0, 0x43}); // REGISTRATION COMPLETE
        }
        return *accept;
    }

    void send_plain(const Bytes& nas) {
        gnb.send_raw(gnb.build_uplink_nas_transport(amf_ue_id, kRanUeId, nas));
    }
    void say(const Bytes& message) { send_plain(nf_test::protect_uplink(keys, uplink++, message)); }
    // The next NAS message, and the NGAP message it came in.
    Bytes hear() {
        heard_in = gnb.receive_raw();
        NgapTestGnb::DownlinkNas dl;
        if (heard_in.empty() || !NgapTestGnb::extract_downlink_nas(heard_in, dl)) {
            return {};
        }
        return nf_test::open_secured_downlink(keys, downlink++, dl.nas_pdu).value_or(Bytes{});
    }
    static Bytes command(const Bytes& eap) {
        return Bytes{0x7E, 0, 0x50} + kCheckedSlice +
               Bytes{0, static_cast<std::uint8_t>(eap.size())} + eap;
    }
    void answer(const Bytes& eap) {
        say(Bytes{0x7E, 0, 0x51} + kCheckedSlice + Bytes{0, static_cast<std::uint8_t>(eap.size())} +
            eap);
    }
    // The whole login. `last`: 0x2A is the right answer.
    void log_in(std::uint8_t last) {
        ASSERT_EQ(hear(), command({1, 1, 0, 5, 1})) << "not asked for its identity";
        answer({2, 1, 0, 8, 1, 'b', 'o', 'b'});
        ASSERT_EQ(hear(), command({1, 2, 0, 6, 4, 9}));
        answer({2, 2, 0, 6, 4, last});
        auto result = command({static_cast<std::uint8_t>(last == 0x2A ? 3 : 4), 2, 0, 4});
        result[2] = 0x52;
        ASSERT_EQ(hear(), result);
    }
    // The CONFIGURATION UPDATE COMMAND. It asks for an acknowledgement.
    static Bytes update(const Bytes& allowed, const Bytes& rejected = {}) {
        auto out = Bytes{0x7E, 0, 0x54, 0xD1};
        if (!allowed.empty()) {
            out = out + tlv(0x15, allowed);
        }
        return rejected.empty() ? out : out + tlv(0x11, rejected);
    }
    void acknowledge() { say({0x7E, 0, 0x55}); }

    // The whole answer.
    Bytes ask_for_session(std::uint8_t id) {
        send_plain(nf_test::build_pdu_session_establishment_request(
            keys, uplink++, id, 1, "internet", 1, 0x000002));
        return hear();
    }

    // The phone goes idle.
    void go_idle() {
        gnb.send_raw(NgapTestGnb::build_ue_context_release_request(
            amf_ue_id, kRanUeId, NgapTestGnb::kCauseRadioConnectionWithUeLost));
        ASSERT_FALSE(gnb.receive_raw().empty());
        gnb.send_raw(gnb.build_ue_context_release_complete(amf_ue_id, kRanUeId));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    Bytes come_back() {
        gnb.send_raw(gnb.build_initial_ue_message(
            kRanUeId, nf_test::build_service_request(keys, uplink++, guti, /*service_type=*/0)));
        auto accept = hear();
        NgapTestGnb::DownlinkNas dl;
        if (NgapTestGnb::extract_downlink_nas(heard_in, dl)) {
            amf_ue_id = dl.amf_ue_id;
        }
        return accept;
    }

    // What an NSSAAF sends to the callback in the AMF's profile.
    long notify(const char* type, const char* path) {
        auto client = make_client();
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = std::string("https://127.0.0.1:7778/namf-callback/v1/") + path;
        req.headers.emplace("content-type", "application/json");
        req.body = json{{"notifType", type}, {"gpsi", kGpsi}, {"snssai", snssai("000002")}}.dump();
        const auto resp = client.send(req);
        return resp.has_value() ? resp->status : 0;
    }

    SliceOwner owner;
    std::optional<Subscription> subscription;
    std::optional<nf_test::SpawnedProcess> nrf, udr, udm, ausf, pcf, smf;
    std::unique_ptr<nf_test::SpawnedProcess> nssaaf, amf;
    NgapTestGnb gnb;
    nf_test::NasKeys keys;
    std::uint64_t amf_ue_id = 0;
    std::uint32_t uplink = 1, downlink = 2;
    Bytes guti, heard_in;
    bool has_context = false;
};

} // namespace

TEST_F(SliceAuthentication, ThePhoneGetsTheSliceAndItsOwnerTakesItBack) {
    ASSERT_NO_FATAL_FAILURE(begin(both_slices()));
    const auto accept = register_phone(kOpenSlice + kCheckedSlice);
    EXPECT_TRUE(has_context);
    EXPECT_EQ(accept.at(4) & 0x10, 0) << "one slice is allowed already";
    EXPECT_TRUE(holds(accept, tlv(0x15, kOpenSlice)));
    EXPECT_TRUE(holds(accept, tlv(0x39, kCheckedSlice))) << "not named as pending";

    ASSERT_NO_FATAL_FAILURE(log_in(0x2A));
    EXPECT_EQ(hear(), update(kOpenSlice + kCheckedSlice));
    acknowledge();
    EXPECT_EQ(owner.logins, 1);
    EXPECT_EQ(owner.calling_station, "9997000001");

    const auto session =
        nf_test::extract_dl_nas_payload_container(ask_for_session(5)).value_or(Bytes{});
    ASSERT_GE(session.size(), 4U);
    EXPECT_EQ(session[3], 0xC2) << "no session in the slice";

    EXPECT_EQ(owner.take_back(), radius::kDisconnectAck);
    // The session ends (5GSM cause #29) and the slice is gone; in either order.
    bool ended = false, told = false;
    for (int i = 0; i < 2; ++i) {
        const auto message = hear();
        if (message == update(kOpenSlice, Bytes{0x42, 1, 0, 0, 2})) {
            told = true;
            acknowledge();
        } else {
            const auto sm = nf_test::extract_dl_nas_payload_container(message).value_or(Bytes{});
            ASSERT_GE(sm.size(), 5U);
            ended = sm[3] == 0xD3 && sm[4] == 29;
        }
    }
    EXPECT_TRUE(ended);
    EXPECT_TRUE(told);
    // TS 24.501 5.4.5.3.1: the request comes back, "payload was not forwarded" (#90).
    EXPECT_TRUE(holds(ask_for_session(6), Bytes{0x12, 6, 0x58, 90}));
}

TEST_F(SliceAuthentication, AWrongAnswerCostsTheSliceOnly) {
    ASSERT_NO_FATAL_FAILURE(begin(both_slices()));
    register_phone(kOpenSlice + kCheckedSlice);
    ASSERT_NO_FATAL_FAILURE(log_in(0x01));
    EXPECT_EQ(hear(), update(kOpenSlice, Bytes{0x42, 1, 0, 0, 2}));
}

TEST_F(SliceAuthentication, APhoneThatCannotBeCheckedDoesNotGetTheSlice) {
    ASSERT_NO_FATAL_FAILURE(begin(both_slices()));
    const auto accept = register_phone(kOpenSlice + kCheckedSlice, /*supports_the_check=*/false);
    EXPECT_TRUE(holds(accept, tlv(0x15, kOpenSlice)));
    EXPECT_TRUE(holds(accept, tlv(0x11, Bytes{0x40, 1, 0, 0, 2})));
    EXPECT_FALSE(holds(accept, tlv(0x39, kCheckedSlice)));
}

TEST_F(SliceAuthentication, WithoutAnySliceThePhoneIsRegisteredAndWaits) {
    ASSERT_NO_FATAL_FAILURE(begin(checked_slice_only()));
    const auto accept = register_phone({});
    ASSERT_EQ(accept.at(2), 0x42);
    EXPECT_FALSE(has_context) << "NGAP has no context without an allowed slice";
    EXPECT_EQ(accept.at(4) & 0x10, 0x10) << "NSSAA to be performed";
    EXPECT_TRUE(holds(accept, tlv(0x39, kCheckedSlice)));

    ASSERT_NO_FATAL_FAILURE(log_in(0x2A));
    EXPECT_EQ(hear(), update(kCheckedSlice));
    NgapTestGnb::InitialContextSetupRequestInfo setup;
    ASSERT_TRUE(NgapTestGnb::parse_initial_context_setup_request(heard_in, setup));
    EXPECT_EQ(setup.sd, (std::array<std::uint8_t, 3>{0, 0, 2}));
    const auto kgnb = aka_crypto::derive_kgnb(keys.kamf, 0, aka_crypto::kAccessType3gpp);
    EXPECT_EQ(setup.security_key, Bytes(kgnb.begin(), kgnb.end()));
    acknowledge();

    // Once more, and this time it fails: no slice is left (TS 24.501 4.6.2.4).
    EXPECT_EQ(notify("SLICE_RE_AUTH", "slice-reauthentication"), 204);
    ASSERT_NO_FATAL_FAILURE(log_in(0x01));
    EXPECT_EQ(hear(), (Bytes{0x7E, 0, 0x47, 0x01, 0x58, 62} + tlv(0x6D, Bytes{0x42, 1, 0, 0, 2})));
    EXPECT_EQ(owner.logins, 2);
}

TEST_F(SliceAuthentication, ASilentPhoneIsAskedFiveTimes) {
    ASSERT_NO_FATAL_FAILURE(begin(both_slices(), {{"t3575_ms", 200}, {"t3555_ms", 200}}));
    register_phone(kOpenSlice + kCheckedSlice);
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(hear(), command({1, 1, 0, 5, 1}));
    }
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(hear(), update(kOpenSlice, Bytes{0x42, 1, 0, 0, 2}));
    }
}

TEST_F(SliceAuthentication, WithoutTheOwnersServerTheSliceKeepsWaiting) {
    ASSERT_NO_FATAL_FAILURE(begin(both_slices(), {{"retry_seconds", 1}}));
    register_phone(kOpenSlice + kCheckedSlice);
    owner.silent = true;
    EXPECT_EQ(hear(), command({1, 1, 0, 5, 1}));
    answer({2, 1, 0, 8, 1, 'b', 'o', 'b'});
    std::this_thread::sleep_for(std::chrono::seconds(3)); // three requests of 300 ms, and the retry
    owner.silent = false;
    ASSERT_NO_FATAL_FAILURE(go_idle());
    EXPECT_EQ(come_back().at(2), 0x4E);
    ASSERT_NO_FATAL_FAILURE(log_in(0x2A));
    EXPECT_EQ(hear(), update(kOpenSlice + kCheckedSlice));
}

TEST_F(SliceAuthentication, AnIdlePhoneHearsOfItWhenItComesBack) {
    ASSERT_NO_FATAL_FAILURE(begin(both_slices()));
    register_phone(kOpenSlice + kCheckedSlice);
    ASSERT_NO_FATAL_FAILURE(log_in(0x2A));
    hear();
    acknowledge();
    ASSERT_NO_FATAL_FAILURE(go_idle());
    EXPECT_EQ(notify("SLICE_REVOCATION", "slice-revocation"), 204);
    std::this_thread::sleep_for(std::chrono::seconds(1));
    EXPECT_EQ(come_back().at(2), 0x4E);
    EXPECT_EQ(hear(), update(kOpenSlice, Bytes{0x42, 1, 0, 0, 2}));
}
