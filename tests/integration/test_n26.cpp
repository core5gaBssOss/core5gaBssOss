// ADR-0930, N26: a phone goes from 5G to 4G and back in idle mode
// (TS 23.502 4.11.1.3.2, 4.11.1.3.3; TS 33.501 8.2, 8.6; TS 29.274 7.3.5 to 7.3.7). The MME is the
// test's own UDP socket, the phone and the gNB too; the AMF and the functions behind it are the
// real ones.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <future>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "aka_crypto/nas_security.hpp"
#include "n26.hpp"
#include "nas_codec.hpp"
#include "nas_keys.hpp"
#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using gtpv2c::Bytes;
using gtpv2c::Cause;
using gtpv2c::IeType;
using gtpv2c::MessageType;
using nf_test::NgapTestGnb;
using nlohmann::json;
using Key = std::array<std::uint8_t, 32>;

constexpr const char* kMmeAddress = "127.0.0.6";
constexpr const char* kServingNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";
constexpr std::array<std::uint8_t, 3> kPlmn{0x99, 0xF9, 0x07}; // 999-70
const Bytes kS1Capability{0xF0, 0x70, 0xC0, 0x40};             // EEA0-3, EIA1-3, UEA0-1, UIA1
constexpr gtpv2c::Guti kGutiFromMme{kPlmn, 0x8001, 0x41, 0xC0112233};

// TS 33.220 B.2 written out again, so that not only the code under test says what the keys are.
Key by_hand(const Key& key, std::uint8_t fc, std::uint32_t count) {
    const Bytes s{fc,
                  static_cast<std::uint8_t>(count >> 24),
                  static_cast<std::uint8_t>(count >> 16),
                  static_cast<std::uint8_t>(count >> 8),
                  static_cast<std::uint8_t>(count),
                  0x00,
                  0x04};
    Key out{};
    unsigned int size = 0;
    HMAC(EVP_sha256(),
         key.data(),
         static_cast<int>(key.size()),
         s.data(),
         s.size(),
         out.data(),
         &size);
    return out;
}

gtpv2c::EpsMmContext a_context() {
    gtpv2c::EpsMmContext out;
    out.ksi = 3;
    out.integrity = 2;
    out.ciphering = 2;
    out.downlink_count = 7;
    out.uplink_count = 9;
    for (std::size_t i = 0; i < out.kasme.size(); ++i) {
        out.kasme[i] = static_cast<std::uint8_t>(i * 7U);
    }
    out.ue_network_capability = kS1Capability;
    out.ue_nr_security_capability = {0xE0, 0xE0};
    out.type = gtpv2c::SecurityContextType::Native;
    return out;
}

// An MME, as far as N26 needs one.
class Mme {
public:
    Mme() : socket_(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) {
        auto own = address(kMmeAddress, 0);
        socklen_t size = sizeof(own);
        const timeval patience{.tv_sec = 5, .tv_usec = 0};
        if (::bind(socket_, reinterpret_cast<sockaddr*>(&own), size) != 0 ||
            ::getsockname(socket_, reinterpret_cast<sockaddr*>(&own), &size) != 0 ||
            ::setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof(patience)) != 0) {
            ADD_FAILURE() << "no socket for the MME";
        }
        port_ = ntohs(own.sin_port);
    }
    ~Mme() { ::close(socket_); }
    Mme(const Mme&) = delete;
    Mme& operator=(const Mme&) = delete;

    std::uint16_t port() const { return port_; }
    void send(std::uint16_t amf_port, const Bytes& datagram) {
        const auto to = address("127.0.0.1", amf_port);
        ::sendto(socket_,
                 datagram.data(),
                 datagram.size(),
                 0,
                 reinterpret_cast<const sockaddr*>(&to),
                 sizeof(to));
    }
    // One message; nullopt after five seconds without.
    std::optional<gtpv2c::Message> receive() {
        Bytes buffer(4096);
        const auto got = ::recv(socket_, buffer.data(), buffer.size(), 0);
        if (got <= 0) {
            return std::nullopt;
        }
        last_.assign(buffer.begin(), buffer.begin() + got);
        return gtpv2c::decode(last_).message;
    }
    const Bytes& last() const { return last_; }

private:
    static sockaddr_in address(const char* ipv4, std::uint16_t port) {
        sockaddr_in out{};
        out.sin_family = AF_INET;
        out.sin_port = htons(port);
        ::inet_pton(AF_INET, ipv4, &out.sin_addr);
        return out;
    }
    int socket_;
    std::uint16_t port_ = 0;
    Bytes last_;
};

json settings_for(const Mme& mme, int port) {
    return {{"bind_address", "127.0.0.1"},
            {"port", port},
            {"advertised_ipv4", "127.0.0.1"},
            {"t3_response_ms", 300},
            {"n3_requests", 3},
            {"mmes",
             json::array({json{{"mme_group_id", kGutiFromMme.mme_group_id},
                               {"mme_code", kGutiFromMme.mme_code},
                               {"ipv4", kMmeAddress},
                               {"port", mme.port()}}})}};
}

Bytes context_request(const gtpv2c::Guti& guti,
                      const Bytes& nas,
                      std::uint32_t sequence,
                      bool without_pdn = true) {
    gtpv2c::Message out{MessageType::ContextRequest, 0, sequence, {}};
    out.ies = {{IeType::Guti, 0, gtpv2c::encode_guti(guti)},
               {IeType::CompleteRequestMessage, 0, gtpv2c::encode_complete_request({false, nas})},
               {IeType::FTeid,
                0,
                gtpv2c::encode_f_teid({gtpv2c::kInterfaceN26Mme, 0x5E, {127, 0, 0, 6}})}};
    if (without_pdn) {
        out.ies.push_back({IeType::CiotSupport, 0, gtpv2c::encode_attach_without_pdn()});
    }
    return gtpv2c::encode(out);
}

Bytes context_acknowledge(std::uint32_t teid, std::uint32_t sequence, Cause cause) {
    return gtpv2c::encode({MessageType::ContextAcknowledge,
                           teid,
                           sequence,
                           {{IeType::Cause, 0, gtpv2c::encode_cause(cause)}}});
}

std::optional<Cause> cause_of(const std::optional<gtpv2c::Message>& message) {
    const auto* ie = message ? gtpv2c::find(*message, IeType::Cause) : nullptr;
    return ie != nullptr ? gtpv2c::decode_cause(ie->value) : std::nullopt;
}

template <class Condition> bool soon(Condition condition) {
    for (int i = 0; i < 100; ++i) {
        if (condition()) {
            return true;
        }
        std::this_thread::sleep_for(50ms);
    }
    return false;
}

// The TRACKING AREA UPDATE REQUEST of a phone that has gone to 4G (TS 24.301 8.2.29), protected
// with its 5G NAS integrity key.
Bytes tracking_area_update(const nf_test::NasKeys& keys, std::uint8_t ksi, std::uint32_t count) {
    Bytes message{
        static_cast<std::uint8_t>(count), 0x07, 0x48, static_cast<std::uint8_t>(ksi << 4)};
    const Bytes old_guti{0x0B, 0xF6, 0x99, 0xF9, 0x07, 0x00, 0x00, 0x00, 1, 2, 3, 4};
    message.insert(message.end(), old_guti.begin(), old_guti.end());
    const auto mac = aka_crypto::nas_mac(keys.knas_int, count, 1, 0, message);
    Bytes out{0x17,
              static_cast<std::uint8_t>(mac >> 24),
              static_cast<std::uint8_t>(mac >> 16),
              static_cast<std::uint8_t>(mac >> 8),
              static_cast<std::uint8_t>(mac)};
    out.insert(out.end(), message.begin(), message.end());
    return out;
}

// SECURITY MODE COMMAND: not ciphered. Its plain message when the MAC is right.
std::optional<Bytes>
open_security_mode_command(const nf_test::NasKeys& keys, std::uint32_t count, const Bytes& pdu) {
    if (pdu.size() < 13 || pdu[0] != 0x7E || (pdu[1] != 3 && pdu[1] != 1)) {
        return std::nullopt;
    }
    const auto mac =
        aka_crypto::nas_mac(keys.knas_int, count, 1, 1, Bytes(pdu.begin() + 6, pdu.end()));
    const auto carried =
        static_cast<std::uint32_t>(pdu[2]) << 24 | static_cast<std::uint32_t>(pdu[3]) << 16 |
        static_cast<std::uint32_t>(pdu[4]) << 8 | static_cast<std::uint32_t>(pdu[5]);
    return mac == carried ? std::optional(Bytes(pdu.begin() + 7, pdu.end())) : std::nullopt;
}

bool contains(const Bytes& message, const Bytes& part) {
    return std::search(message.begin(), message.end(), part.begin(), part.end()) != message.end();
}

} // namespace

TEST(Gtpv2c, TheOctetsAreThoseOfTheSpecification) {
    // 5.1, 5.5.1, 8.2.1, 8.4: version 2 with a TEID, length without the first four octets.
    EXPECT_EQ(context_acknowledge(0x01020304, 0x0A0B0C, Cause::RequestAccepted),
              (Bytes{0x48, 132, 0, 14, 1, 2, 3, 4, 0x0A, 0x0B, 0x0C, 0, 2, 0, 2, 0, 16, 0}));
    EXPECT_EQ(gtpv2c::encode_imsi("999700000000001"),
              (Bytes{0x99, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF1}));
    EXPECT_EQ(gtpv2c::encode_guti(kGutiFromMme),
              (Bytes{0x99, 0xF9, 0x07, 0x80, 0x01, 0x41, 0xC0, 0x11, 0x22, 0x33}));
    // 8.22: V4, interface type 40, S10/N26 AMF GTP-C.
    EXPECT_EQ(gtpv2c::encode_f_teid({gtpv2c::kInterfaceN26Amf, 0x11223344, {10, 0, 0, 1}}),
              (Bytes{0x80 | 40, 0x11, 0x22, 0x33, 0x44, 10, 0, 0, 1}));
}

TEST(Gtpv2c, WhatIsWrittenIsReadAgainAndNothingCutShortIsReadPastItsEnd) {
    auto context = a_context();
    context.next_hop = gtpv2c::NextHop{.nh = context.kasme, .ncc = 5};
    context.mei = "4370816125816151";
    const auto element = gtpv2c::encode_mm_context(context);
    EXPECT_EQ(gtpv2c::decode_mm_context(element), context);
    for (std::size_t n = 0; n < element.size(); ++n) {
        (void)gtpv2c::decode_mm_context(Bytes(element.begin(), element.begin() + n)); // under ASan
    }
    const auto datagram = context_request(kGutiFromMme, Bytes(300, 0xAB), 0x123456);
    const auto message = gtpv2c::decode(datagram).message;
    ASSERT_TRUE(message.has_value());
    EXPECT_EQ(gtpv2c::encode(*message), datagram);
    for (std::size_t n = 0; n < datagram.size(); ++n) {
        EXPECT_FALSE(gtpv2c::decode({datagram.data(), n}).message.has_value()) << n;
    }
    EXPECT_FALSE(gtpv2c::encode_imsi("99970000000000112").has_value());
}

TEST(N26Keys, AreThoseOfAnnexAInBothDirections) {
    amf::UeSecurityContext security;
    security.supi = nf_test::kTestSupi;
    for (std::size_t i = 0; i < security.kamf.size(); ++i) {
        security.kamf[i] = static_cast<std::uint8_t>(0xA0 + i);
    }
    security.ngksi = 2;
    security.downlink_count = 12;
    security.ue_security_capability = {0xE0, 0x60};
    security.eps_algorithms = amf::NasAlgorithms{.ciphering = 1, .integrity = 2};
    security.s1_ue_network_capability = kS1Capability;
    security.pei = "imeisv-4370816125816151";
    const auto to_4g = amf::mapped_eps_context(security, 0x105);
    Key kamf{};
    std::copy(security.kamf.begin(), security.kamf.end(), kamf.begin());
    EXPECT_EQ(to_4g.kasme, by_hand(kamf, 0x73, 0x105)); // A.14.1
    EXPECT_EQ(to_4g.ksi, 2);
    EXPECT_EQ(to_4g.ciphering, 1);
    EXPECT_EQ(to_4g.integrity, 2);
    EXPECT_EQ(to_4g.uplink_count, 0x105U);
    EXPECT_EQ(to_4g.downlink_count, 12U);
    EXPECT_EQ(to_4g.mei, "4370816125816151");
    EXPECT_EQ(to_4g.type, gtpv2c::SecurityContextType::Mapped);

    const auto from_4g = amf::mapped_from_eps(a_context());
    EXPECT_TRUE(std::ranges::equal(from_4g.kamf, by_hand(a_context().kasme, 0x75, 9))); // A.15.1
    EXPECT_EQ(from_4g.ngksi, 8 | 3);
    auto older = a_context();
    older.ue_nr_security_capability.clear();
    EXPECT_EQ(amf::mapped_from_eps(older).ue_security_capability, (Bytes{0xE0, 0x60})); // 8.2
}

TEST(N26Identity, AGutiIsMappedAsTheSpecificationSays) {
    // TS 23.003 2.10.2.1.2.
    EXPECT_EQ(amf::mme_id_of(0x80, 0b0000000101, 0b000001), (amf::MmeId{0x8001, 0x41}));
    EXPECT_EQ(amf::mme_id_of(0xAB, 0x3FF, 0x3F), (amf::MmeId{0xABFF, 0xFF}));
    EXPECT_EQ(amf::plmn_octets("999", "70"), kPlmn);
    EXPECT_EQ(amf::plmn_octets("310", "410"), (std::array<std::uint8_t, 3>{0x13, 0x00, 0x14}));
}

TEST(N26Settings, ThatCannotWorkAreRefused) {
    const Mme mme;
    const auto good = settings_for(mme, 2123);
    ASSERT_TRUE(amf::parse_n26(good).has_value());
    EXPECT_FALSE(amf::parse_n26(json::object())->enabled());
    const auto with = [&](const char* name, json value) {
        auto out = good;
        out[name] = std::move(value);
        return amf::parse_n26(out).has_value();
    };
    EXPECT_FALSE(with("bind_address", "amf"));
    EXPECT_FALSE(with("advertised_ipv4", "0.0.0.0"));
    EXPECT_FALSE(with("mmes", json::array()));
    EXPECT_FALSE(with("n3_requests", 0));
    EXPECT_FALSE(with("port", 70000));
    EXPECT_FALSE(with("ciphering_priority", json::array({"EEA9"})));
    EXPECT_FALSE(with("mmes", json::array({good["mmes"][0], good["mmes"][0]})));
}

TEST(N26Nas, TheSecurityModeCommandTellsThePhoneItsAlgorithmsIn4G) {
    nf_test::NasKeys keys;
    const auto command =
        amf::nas::encode_security_mode_command(keys.knas_int,
                                               keys.knas_enc,
                                               {0xE0, 0x60},
                                               0,
                                               false,
                                               {},
                                               {.ngksi = 0x0B,
                                                .eps_algorithms = 0x21,
                                                .s1_ue_network_capability = kS1Capability,
                                                .whole_request = true});
    const auto plain = open_security_mode_command(keys, 0, command);
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ((*plain)[4], 0x0B);                      // a mapped security context
    EXPECT_TRUE(contains(*plain, {0x57, 0x21}));       // 8.2.25.4
    EXPECT_TRUE(contains(*plain, {0x36, 0x01, 0x02})); // 8.2.25.5, RINMR
    EXPECT_TRUE(contains(*plain, {0x19, 0x04, 0xF0, 0x70, 0xC0, 0x40})); // 8.2.25.8
}

TEST(N26Nas, ATrackingAreaUpdateIsThePhonesOwnOrRefused) {
    nf_test::NasKeys keys;
    keys.knas_int[3] = 0x55;
    const auto verify = [&](const Bytes& nas, std::uint8_t ksi, std::uint32_t next) {
        return amf::nas::verify_eps_request(keys.knas_int, next, ksi, false, nas);
    };
    const auto request = tracking_area_update(keys, 4, 0x1FE);
    EXPECT_EQ(verify(request, 4, 0x1F0), 0x1FEU);
    EXPECT_FALSE(verify(request, 5, 0x1F0).has_value()); // another key set
    auto changed = request;
    changed.back() ^= 1;
    EXPECT_FALSE(verify(changed, 4, 0x1F0).has_value());
    EXPECT_FALSE(verify(request, 4, 0x200).has_value()); // sent before: the COUNT is of the past
    for (std::size_t n = 0; n < request.size(); ++n) {
        EXPECT_FALSE(verify(Bytes(request.begin(), request.begin() + n), 4, 0x1F0).has_value());
    }
}

// Without the functions behind it: what the AMF's N26 does with an MME that is lost, repeats
// itself, or refuses.
struct N26Alone : ::testing::Test {
    Mme mme;
    std::atomic<int> given{0};
    std::atomic<int> moved{0};
    amf::N26 n26{*amf::parse_n26(settings_for(mme, 0)),
                 kPlmn,
                 {[this](const gtpv2c::Guti& guti,
                         const gtpv2c::CompleteRequest&) -> tl::expected<amf::N26::Phone, Cause> {
                      ++given;
                      if (guti.m_tmsi != 1) {
                          return tl::make_unexpected(Cause::ImsiNotKnown);
                      }
                      return amf::N26::Phone{"999700000000001", a_context()};
                  },
                  [this](const gtpv2c::Guti&) { ++moved; }}};
    const gtpv2c::Guti own{kPlmn, 0, 0, 1};
};

TEST_F(N26Alone, ARequestThatComesAgainHasTheSameAnswerAndThePhoneMovesOnce) {
    const auto request = context_request(own, {1, 2, 3}, 77);
    mme.send(n26.port(), request);
    const auto first = mme.receive();
    ASSERT_EQ(cause_of(first), Cause::RequestAccepted);
    EXPECT_EQ(first->teid, 0x5EU);
    EXPECT_EQ(first->sequence, 77U);
    EXPECT_EQ(gtpv2c::decode_imsi(gtpv2c::find(*first, IeType::Imsi)->value), "999700000000001");
    EXPECT_EQ(gtpv2c::decode_mm_context(gtpv2c::find(*first, IeType::MmContextEps)->value),
              a_context());
    const auto datagram = mme.last();
    mme.send(n26.port(), request);
    ASSERT_TRUE(mme.receive().has_value());
    EXPECT_EQ(mme.last(), datagram);
    EXPECT_EQ(given, 1);
    // 7.6: without an acknowledgement the answer comes again by itself.
    ASSERT_TRUE(mme.receive().has_value());
    EXPECT_EQ(mme.last(), datagram);

    const auto teid = gtpv2c::decode_f_teid(gtpv2c::find(*first, IeType::FTeid)->value)->teid;
    mme.send(n26.port(), context_acknowledge(teid + 1, 77, Cause::RequestAccepted));
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(moved, 0); // not for this tunnel
    mme.send(n26.port(), context_acknowledge(teid, 77, Cause::RequestAccepted));
    mme.send(n26.port(), context_acknowledge(teid, 77, Cause::RequestAccepted));
    EXPECT_TRUE(soon([&] { return moved == 1; }));
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(moved, 1);
}

TEST_F(N26Alone, APhoneThatTheMmeCannotServeOrRefusesStays) {
    mme.send(n26.port(), context_request(own, {1}, 5, /*without_pdn=*/false));
    EXPECT_EQ(cause_of(mme.receive()), Cause::RequestRejected);
    EXPECT_EQ(given, 0);
    mme.send(n26.port(), context_request({kPlmn, 0, 0, 2}, {1}, 6));
    EXPECT_EQ(cause_of(mme.receive()), Cause::ImsiNotKnown);
    mme.send(n26.port(), context_request(own, {1}, 7));
    const auto answer = mme.receive();
    ASSERT_EQ(cause_of(answer), Cause::RequestAccepted);
    const auto teid = gtpv2c::decode_f_teid(gtpv2c::find(*answer, IeType::FTeid)->value)->teid;
    mme.send(n26.port(), context_acknowledge(teid, 7, Cause::RequestRejected));
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(moved, 0);
}

TEST_F(N26Alone, AnEchoIsAnsweredAndAnotherVersionIsTold) {
    mme.send(n26.port(), gtpv2c::encode({MessageType::EchoRequest, {}, 9, {}}));
    const auto echo = mme.receive();
    ASSERT_TRUE(echo.has_value());
    EXPECT_EQ(echo->type, MessageType::EchoResponse);
    EXPECT_EQ(echo->sequence, 9U);
    mme.send(n26.port(), {0x32, 1, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0}); // GTPv1
    const auto other = mme.receive();
    ASSERT_TRUE(other.has_value());
    EXPECT_EQ(other->type, MessageType::VersionNotSupportedIndication);
}

TEST_F(N26Alone, TheMmeIsAskedAgainWhenItDoesNotAnswer) {
    auto asking =
        std::async(std::launch::async, [&] { return n26.ask(kGutiFromMme, {0x17, 1, 2, 3}); });
    const auto first = mme.receive();
    ASSERT_TRUE(first.has_value());
    const auto datagram = mme.last();
    const auto again = mme.receive();
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(mme.last(), datagram);
    EXPECT_EQ(first->type, MessageType::ContextRequest);
    EXPECT_EQ(gtpv2c::decode_guti(gtpv2c::find(*first, IeType::Guti)->value), kGutiFromMme);
    const auto nas = gtpv2c::decode_complete_request(
        gtpv2c::find(*first, IeType::CompleteRequestMessage)->value);
    ASSERT_TRUE(nas.has_value());
    EXPECT_EQ(nas->nas, (Bytes{0x17, 1, 2, 3}));
    const auto teid = gtpv2c::decode_f_teid(gtpv2c::find(*first, IeType::FTeid)->value)->teid;
    mme.send(n26.port(),
             gtpv2c::encode({MessageType::ContextResponse,
                             teid,
                             first->sequence,
                             {{IeType::Cause, 0, gtpv2c::encode_cause(Cause::ContextNotFound)}}}));
    const auto answer = asking.get();
    ASSERT_FALSE(answer.has_value());
    EXPECT_EQ(answer.error(), "its MME refused with cause 64");

    EXPECT_EQ(n26.ask({kPlmn, 1, 1, 1}, {}).error(), "no MME has the identity in its GUTI");
    EXPECT_EQ(n26.ask(kGutiFromMme, {}).error(), "its MME did not answer");
}

// --- The whole core ---

namespace {

constexpr std::uint16_t kN26Port = 21230;

class Lab {
public:
    explicit Lab(const Mme& mme) {
        std::ifstream in(CONFIG_DIR "/amf.json");
        auto config = json::parse(in);
        config["n26"] = settings_for(mme, kN26Port);
        const auto path = ::testing::TempDir() + "n26_amf.json";
        std::ofstream(path) << config.dump(2);
        ::setenv("AMF_CONFIG_FILE", path.c_str(), 1);
        amf = std::make_unique<nf_test::SpawnedProcess>(AMF_PATH);
        ::unsetenv("AMF_CONFIG_FILE");
    }
    nf_test::SpawnedProcess nrf{NRF_PATH};
    nf_test::SpawnedProcess udr{UDR_PATH};
    nf_test::SpawnedProcess udm{UDM_PATH};
    nf_test::SpawnedProcess ausf{AUSF_PATH};
    nf_test::SpawnedProcess pcf{PCF_PATH};
    std::unique_ptr<nf_test::SpawnedProcess> amf;
};

void wait_for_the_core(NgapTestGnb& gnb) {
    sbi_core::http2::Client client(
        sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                   .key_path = CERTS_DIR "/hello-nf/key.pem",
                                   .ca_path = CERTS_DIR "/ca/ca.crt",
                                   .verify = {}});
    for (const char* url : {"https://127.0.0.1:7781/",
                            "https://127.0.0.1:7780/",
                            "https://127.0.0.1:7782/",
                            "https://127.0.0.1:7783/"}) {
        ASSERT_TRUE(soon([&] {
            sbi_core::http2::ClientRequest request;
            request.method = "GET";
            request.url = url;
            return client.send(request).has_value();
        })) << url;
    }
    ASSERT_TRUE(nf_test::wait_ue_can_register());
    ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb.ng_setup(0x000095));
}

Bytes with(Bytes message, const Bytes& more) {
    message.insert(message.end(), more.begin(), more.end());
    return message;
}

const Bytes kS1Mode{0x10, 0x01, 0x01}; // 5GMM capability: S1 mode supported
const Bytes kS1CapabilityIe{0x17, 0x04, 0xF0, 0x70, 0xC0, 0x40};

} // namespace

TEST(N26, APhoneGoesTo4GWithItsKeysAndIsGoneHere) {
    Mme mme;
    const Lab lab(mme);
    NgapTestGnb gnb;
    ASSERT_NO_FATAL_FAILURE(wait_for_the_core(gnb));

    const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
    gnb.send_raw(gnb.build_initial_ue_message(1, request));
    NgapTestGnb::DownlinkNas nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto challenge = nf_test::parse_authentication_request(nas.nas_pdu);
    ASSERT_TRUE(challenge.has_value());
    const auto res_star = nf_test::compute_res_star(*challenge, kServingNetworkName);
    ASSERT_TRUE(res_star.has_value());
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, 1, nf_test::build_authentication_response(*res_star)));
    const auto keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName);
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    ASSERT_TRUE(open_security_mode_command(keys, 0, nas.nas_pdu).has_value());
    // That it can go to 4G is told only now, in the whole request.
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id,
        1,
        nf_test::build_security_mode_complete(
            keys, 0, with(with(request, kS1Mode), kS1CapabilityIe))));

    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto second = open_security_mode_command(keys, 1, nas.nas_pdu);
    ASSERT_TRUE(second.has_value()) << "no second SECURITY MODE COMMAND";
    EXPECT_TRUE(contains(*second, {0x57, 0x22})); // 128-EEA2, 128-EIA2
    EXPECT_TRUE(contains(*second, {0x19, 0x04, 0xF0, 0x70, 0xC0, 0x40}));
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, 1, nf_test::build_security_mode_complete(keys, 1)));

    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto accept = nf_test::open_secured_downlink(keys, 2, nas.nas_pdu);
    ASSERT_TRUE(accept.has_value());
    const auto guti = nf_test::extract_guti_from_registration_accept(*accept);
    ASSERT_TRUE(guti.has_value());
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, 1, nf_test::build_registration_complete(keys, 2)));

    // The phone is in 4G. Its GUTI there is mapped from the 5G-GUTI, octets 2 to 11.
    const auto& g = *guti;
    ASSERT_EQ(g.size(), 11U);
    const auto id =
        amf::mme_id_of(g[4], static_cast<std::uint16_t>(g[5] << 2 | g[6] >> 6), g[6] & 0x3F);
    const gtpv2c::Guti mapped{{g[1], g[2], g[3]},
                              id.group_id,
                              id.code,
                              static_cast<std::uint32_t>(g[7]) << 24 |
                                  static_cast<std::uint32_t>(g[8]) << 16 |
                                  static_cast<std::uint32_t>(g[9]) << 8 | g[10]};
    auto forged = tracking_area_update(keys, 0, 3);
    forged.back() ^= 1;
    std::uint32_t sequence = 10;
    EXPECT_TRUE(soon([&] { // the AMF has read the REGISTRATION COMPLETE
        mme.send(kN26Port, context_request(mapped, forged, ++sequence));
        return cause_of(mme.receive()) == Cause::UserAuthenticationFailed;
    }));

    mme.send(kN26Port, context_request(mapped, tracking_area_update(keys, 0, 3), 2));
    const auto answer = mme.receive();
    ASSERT_EQ(cause_of(answer), Cause::RequestAccepted);
    EXPECT_EQ("imsi-" + *gtpv2c::decode_imsi(gtpv2c::find(*answer, IeType::Imsi)->value),
              nf_test::kTestSupi);
    const auto context =
        gtpv2c::decode_mm_context(gtpv2c::find(*answer, IeType::MmContextEps)->value);
    ASSERT_TRUE(context.has_value());
    EXPECT_EQ(context->kasme, by_hand(keys.kamf, 0x73, 3)); // what the phone derives itself
    EXPECT_EQ(context->uplink_count, 3U);
    EXPECT_EQ(context->ksi, 0);
    EXPECT_EQ(context->ciphering, 2);
    EXPECT_EQ(context->integrity, 2);
    EXPECT_EQ(context->ue_network_capability, kS1Capability);

    const auto teid = gtpv2c::decode_f_teid(gtpv2c::find(*answer, IeType::FTeid)->value)->teid;
    mme.send(kN26Port, context_acknowledge(teid, 2, Cause::RequestAccepted));
    EXPECT_TRUE(soon([&] {
        mme.send(kN26Port, context_request(mapped, tracking_area_update(keys, 0, 4), ++sequence));
        std::optional<gtpv2c::Message> said;
        do { // the answers before it come again as long as they aren't acknowledged
            said = mme.receive();
        } while (said.has_value() && said->sequence != sequence);
        return cause_of(said) == Cause::ImsiNotKnown;
    })) << "the AMF still has the phone";
}

TEST(N26, APhoneComesFrom4GWithTheKeysOfItsMme) {
    Mme mme;
    const Lab lab(mme);
    NgapTestGnb gnb;
    ASSERT_NO_FATAL_FAILURE(wait_for_the_core(gnb));

    // 5.5.1.3.2: mobility registration updating, the 5G-GUTI mapped from the GUTI 8001 41 C0112233,
    // the UE security capability, "registered in 4G", and the TRACKING AREA UPDATE REQUEST.
    const Bytes tau{0x17, 1, 2, 3, 4, 9, 0x07, 0x48, 0x30};
    auto request = Bytes{
        0x7E, 0x00, 0x41, 0x7A, 0x00, 0x0B, 0xF2, 0x99, 0xF9,
        0x07, 0x80, 0x01, 0x41, 0xC0, 0x11, 0x22, 0x33, 0x2E,
        0x02, 0xE0, 0x60, 0x2B, 0x01, 0x01, 0x70, 0x00, static_cast<std::uint8_t>(tau.size())};
    request.insert(request.end(), tau.begin(), tau.end());
    gnb.send_raw(gnb.build_initial_ue_message(1, request));

    const auto asked = mme.receive();
    ASSERT_TRUE(asked.has_value());
    ASSERT_EQ(asked->type, MessageType::ContextRequest);
    EXPECT_EQ(gtpv2c::decode_guti(gtpv2c::find(*asked, IeType::Guti)->value), kGutiFromMme);
    const auto complete = gtpv2c::decode_complete_request(
        gtpv2c::find(*asked, IeType::CompleteRequestMessage)->value);
    ASSERT_TRUE(complete.has_value());
    EXPECT_EQ(complete->nas, tau);
    const auto teid = gtpv2c::decode_f_teid(gtpv2c::find(*asked, IeType::FTeid)->value)->teid;
    const std::string imsi = std::string(nf_test::kTestSupi).substr(5);
    mme.send(kN26Port,
             gtpv2c::encode(
                 {MessageType::ContextResponse,
                  teid,
                  asked->sequence,
                  {{IeType::Cause, 0, gtpv2c::encode_cause(Cause::RequestAccepted)},
                   {IeType::Imsi, 0, *gtpv2c::encode_imsi(imsi)},
                   {IeType::MmContextEps, 0, gtpv2c::encode_mm_context(a_context())},
                   {IeType::FTeid,
                    0,
                    gtpv2c::encode_f_teid({gtpv2c::kInterfaceN26Mme, 0x77, {127, 0, 0, 6}})}}}));
    const auto acknowledged = mme.receive();
    ASSERT_TRUE(acknowledged.has_value());
    EXPECT_EQ(acknowledged->type, MessageType::ContextAcknowledge);
    EXPECT_EQ(acknowledged->teid, 0x77U);
    EXPECT_EQ(cause_of(acknowledged), Cause::RequestAccepted);

    // The phone maps its keys itself.
    nf_test::NasKeys keys;
    keys.kamf = by_hand(a_context().kasme, 0x75, 9);
    aka_crypto::Kamf kamf{};
    std::copy(keys.kamf.begin(), keys.kamf.end(), kamf.begin());
    keys.knas_int = amf::nas_int_key(kamf, {.ciphering = 2, .integrity = 2}, amf::Access::ThreeGpp);
    keys.knas_enc = amf::nas_enc_key(kamf, {.ciphering = 2, .integrity = 2}, amf::Access::ThreeGpp);
    NgapTestGnb::DownlinkNas nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto command = open_security_mode_command(keys, 0, nas.nas_pdu);
    ASSERT_TRUE(command.has_value()) << "no SECURITY MODE COMMAND with the mapped keys";
    EXPECT_EQ((*command)[4], 8 | 3);
    EXPECT_TRUE(contains(*command, {0x57, 0x22}));
    EXPECT_TRUE(contains(*command, {0x36, 0x01, 0x02}));
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id,
        1,
        nf_test::build_security_mode_complete(
            keys, 0, with(with(request, kS1Mode), kS1CapabilityIe))));

    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto accept = nf_test::open_secured_downlink(keys, 1, nas.nas_pdu);
    ASSERT_TRUE(accept.has_value());
    EXPECT_EQ((*accept)[2], 0x42);
    EXPECT_TRUE(nf_test::extract_guti_from_registration_accept(*accept).has_value());
}

TEST(N26, APhoneWhoseMmeIsNotKnownRegistersWithItsOwnIdentity) {
    Mme mme;
    const Lab lab(mme);
    NgapTestGnb gnb;
    ASSERT_NO_FATAL_FAILURE(wait_for_the_core(gnb));
    gnb.send_raw(gnb.build_initial_ue_message(
        1, {0x7E, 0x00, 0x41, 0x7A, 0x00, 0x0B, 0xF2, 0x99, 0xF9, 0x07, 0x81, 0x01,
            0x41, 0xC0, 0x11, 0x22, 0x33, 0x2E, 0x02, 0xE0, 0x60, 0x2B, 0x01, 0x01,
            0x70, 0x00, 0x09, 0x17, 0x01, 0x02, 0x03, 0x04, 0x09, 0x07, 0x48, 0x30}));
    NgapTestGnb::DownlinkNas nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    EXPECT_EQ(nas.nas_pdu, (Bytes{0x7E, 0x00, 0x44, 0x09})); // UE identity cannot be derived
}
