// ADR-0831: a phone registers, registers again and leaves through real pcscf, icscf, scscf, hss and
// nrf processes, over UDP and TCP.
//
// Here the P-CSCF runs with ipsec "off": IPsec needs CAP_NET_ADMIN and two network stacks. With
// PCSCF_TEST_GM_ADDRESS and PCSCF_TEST_UE_ADDRESS set, the test starts no process, talks to a
// P-CSCF at the first address and protects its own side with the kernel's IPsec
// (tests/integration/run_pcscf_ipsec.sh).

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "pcscf_test_ue.hpp"
#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;
using namespace pcscf;
using namespace pcscf_test;
using scscf_test::code;

std::string env(const char* name, const char* otherwise) {
    const char* value = std::getenv(name);
    return value != nullptr ? value : otherwise;
}

const bool kRemote = std::getenv("PCSCF_TEST_GM_ADDRESS") != nullptr;
const std::string kGm = env("PCSCF_TEST_GM_ADDRESS", "127.0.0.1");
const std::string kUe = env("PCSCF_TEST_UE_ADDRESS", "127.0.0.1");
constexpr std::uint16_t kGmPort = 5060;

class Network { // the IMS core, unless it runs elsewhere
public:
    Network() {
        if (kRemote) {
            return;
        }
        const auto path = std::filesystem::path(::testing::TempDir()) / "pcscf-test.json";
        std::ifstream in(CONFIG_DIR "/pcscf.json");
        auto config = json::parse(in);
        config["ipsec"] = "off";
        std::ofstream(path) << config.dump();
        setenv("PCSCF_CONFIG_FILE", path.c_str(), 1);
        for (const auto* program : {NRF_PATH, HSS_PATH, SCSCF_PATH, ICSCF_PATH, PCSCF_PATH}) {
            processes_.push_back(std::make_unique<nf_test::SpawnedProcess>(program));
        }
        unsetenv("PCSCF_CONFIG_FILE");
        for (const std::uint16_t port :
             std::array<std::uint16_t, 6>{7777, 7828, 6060, 6061, 6062, 5060}) {
            EXPECT_TRUE(nf_test::wait_tcp_listening(port)) << port;
        }
    }

private:
    std::vector<std::unique_ptr<nf_test::SpawnedProcess>> processes_;
};

class Phone {
public:
    explicit Phone(bool tcp, const Algorithms& algorithms) : tcp_(tcp), algorithms_(algorithms) {
        state_.contact = "sip:ue@" + kUe + ":" + std::to_string(kServer);
        if (kRemote) {
            ipsec_ = make_kernel_ipsec(kUe, {7100, 7101, 7102, 7103, kServer});
        }
        if (!tcp) {
            server_ = std::make_unique<Socket>(kUe, kServer, false);
        }
    }

    // The challenge to an unprotected REGISTER; nullptr if there is none.
    Message challenge() {
        fresh_ports();
        Socket plain(kUe, 0, tcp_);
        auto m = state_.request("");
        dress(*m, kUe, 5060, list(), tcp_);
        m->header(resip::h_Vias).front().param(resip::p_rport);
        if (!plain.send(encoded(*m), kGm, kGmPort)) {
            return nullptr;
        }
        auto answer = plain.receive(10s);
        return answer ? std::move(answer->message) : nullptr;
    }
    // Over the associations in use, offering new ones.
    Message protected_register() {
        auto* connection = current_.get();
        const auto through = pcscf_;
        fresh_ports();
        auto m = state_.request("");
        dress(*m, kUe, kServer, list(), tcp_);
        return exchange(*connection, *m, through);
    }
    // Sets up the associations of a challenge, then answers it over them.
    Message answer(const resip::SipMessage& challenge) {
        const auto servers = parse_mechanisms(challenge.header(resip::h_SecurityServers));
        const auto agreed = agree({algorithms_}, servers);
        if (!agreed) {
            ADD_FAILURE() << "no Security-Server with our algorithms";
            return nullptr;
        }
        const auto secrets = usim(challenge);
        if (ipsec_) {
            protect(agreed->ue, secrets.ck, secrets.ik);
        }
        auto m = state_.answer(
            challenge, {secrets.res.begin(), secrets.res.end()}, secrets.ik, secrets.ck);
        dress(*m, kUe, kServer, list(), tcp_);
        for (const auto& server : challenge.header(resip::h_SecurityServers)) {
            m->header(resip::h_SecurityVerifies).push_back(server);
        }
        auto fresh = std::make_unique<Socket>(kUe, ports_.port_client, tcp_);
        auto result = exchange(*fresh, *m, agreed->ue);
        current_ = std::move(fresh);
        pcscf_ = agreed->ue;
        return result;
    }
    // Sends to the protected port from a port without associations. True if anything comes back.
    bool answered_without_association() {
        Socket other(kUe, 7200, false);
        auto m = state_.request("");
        dress(*m, kUe, 7200, list());
        other.send(encoded(*m), kGm, 5062);
        return other.receive(2s).has_value();
    }
    void leave() { state_.expires = 0; }
    const SaEnd& pcscf() const { return pcscf_; }

private:
    static constexpr std::uint16_t kServer = 7150;

    Mechanisms list() const { return {offer(ports_, algorithms_)}; }
    void fresh_ports() {
        ++round_;
        ports_ = {.spi_client = 0x10000U + (round_ * 2),
                  .spi_server = 0x10001U + (round_ * 2),
                  .port_client = static_cast<std::uint16_t>(7100 + (round_ % 4)),
                  .port_server = kServer};
    }
    // 33.203 7.1: over UDP the answer comes from the P-CSCF's client port to our server port, over
    // TCP on the same connection.
    Message exchange(Socket& from, const resip::SipMessage& m, const SaEnd& pcscf) {
        if (!from.send(encoded(m), kGm, pcscf.port_server)) {
            return nullptr;
        }
        auto got = (tcp_ ? from : *server_).receive(10s);
        if (!got) {
            return nullptr;
        }
        EXPECT_EQ(got->from_port, tcp_ ? pcscf.port_server : pcscf.port_client);
        return std::move(got->message);
    }
    void protect(const SaEnd& pcscf, const Key128& ck, const Key128& ik) {
        const auto add = [&](bool to_us, bool from_server) {
            const auto& sender = to_us ? pcscf : ports_;
            const auto& receiver = to_us ? ports_ : pcscf;
            // Always between a client and a server port.
            const auto from = from_server ? sender.port_server : sender.port_client;
            const auto to = from_server ? receiver.port_client : receiver.port_server;
            EXPECT_TRUE(
                ipsec_->add({.from = {.ip = to_us ? kGm : kUe, .port = from},
                             .to = {.ip = to_us ? kUe : kGm, .port = to},
                             .spi = from_server ? receiver.spi_client : receiver.spi_server,
                             .inbound = to_us,
                             .algorithms = algorithms_,
                             .keys = esp_keys(algorithms_, ck, ik, to_us, from_server).value()}));
        };
        add(false, false);
        add(false, true);
        add(true, false);
        add(true, true);
    }

    bool tcp_;
    Algorithms algorithms_;
    scscf_test::Ue state_;
    std::unique_ptr<Ipsec> ipsec_;
    std::unique_ptr<Socket> server_;
    std::unique_ptr<Socket> current_;
    SaEnd ports_;
    SaEnd pcscf_;
    unsigned int round_ = 0;
};

struct Case {
    const char* name;
    bool tcp;
    Algorithms algorithms;
};

class PcscfRegistration : public ::testing::TestWithParam<Case> {};

TEST_P(PcscfRegistration, APhoneRegistersAgainAndLeaves) {
    const Network network;
    Phone phone(GetParam().tcp, GetParam().algorithms);
    Message challenge;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            challenge = phone.challenge();
            return challenge && code(*challenge) == 401;
        },
        30s))
        << "never challenged: the CSCFs get their tokens from the NRF first";
    EXPECT_FALSE(challenge->header(resip::h_WWWAuthenticates)
                     .front()
                     .exists(resip::ExtensionParameter("ck")));

    auto ok = phone.answer(*challenge);
    ASSERT_TRUE(ok);
    ASSERT_EQ(code(*ok), 200);
    EXPECT_TRUE(ok->exists(resip::h_ServiceRoutes));
    EXPECT_TRUE(ok->exists(resip::h_PAssociatedUris));
    const auto first = phone.pcscf();

    // The S-CSCF accepts a protected REGISTER as it is, or challenges it.
    auto again = phone.protected_register();
    ASSERT_TRUE(again);
    if (code(*again) == 401) {
        again = phone.answer(*again);
        ASSERT_TRUE(again);
        EXPECT_EQ(phone.pcscf().port_server, first.port_server);
        EXPECT_NE(phone.pcscf().port_client, first.port_client);
    }
    EXPECT_EQ(code(*again), 200);

    EXPECT_FALSE(phone.answered_without_association());

    phone.leave();
    auto gone = phone.protected_register();
    ASSERT_TRUE(gone);
    if (code(*gone) == 401) {
        gone = phone.answer(*gone);
        ASSERT_TRUE(gone);
    }
    EXPECT_EQ(code(*gone), 200);
}

INSTANTIATE_TEST_SUITE_P(
    Gm,
    PcscfRegistration,
    ::testing::Values(
        Case{"UdpGcm", false, {.integrity = "null", .encryption = "aes-gcm-us"}},
        Case{"TcpGcm", true, {.integrity = "null", .encryption = "aes-gcm-us"}},
        Case{"UdpSha2", false, {.integrity = "hmac-sha2-256-128", .encryption = "null"}},
        Case{"UdpGmac", false, {.integrity = "aes-gmac-us", .encryption = "null"}},
        Case{"UdpSha1Cbc", false, {.integrity = "hmac-sha-1-96", .encryption = "aes-cbc"}}),
    [](const auto& i) { return i.param.name; });

} // namespace
