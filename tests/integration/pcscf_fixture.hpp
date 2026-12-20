#pragma once

// The P-CSCF's parts without sockets, kernel or core network: a phone, a scripted core and a clock.

#include <chrono>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "associations.hpp"
#include "pcscf_test_ue.hpp"
#include "register_proxy.hpp"

#include <gtest/gtest.h>

namespace pcscf_test {

using namespace std::chrono_literals;
using namespace pcscf;
using scscf_test::code;
using scscf_test::kDomain;
using scscf_test::kImpi;
using scscf_test::kImpu;

inline const Algorithms kGcm{.integrity = "null", .encryption = "aes-gcm-us"};
inline const Algorithms kSha2{.integrity = "hmac-sha2-256-128", .encryption = "null"};
inline const Algorithms kSha1{.integrity = "hmac-sha-1-96", .encryption = "aes-cbc"};
constexpr auto kUeIp = "192.0.2.10";

class FakeIpsec : public Ipsec {
public:
    bool add(const SecurityAssociation& sa) override {
        if (refuse_after && sas.size() >= *refuse_after) {
            return false;
        }
        EXPECT_TRUE(sas.emplace(std::pair{sa.to.ip, sa.spi}, sa).second) << "SPI in use";
        return true;
    }
    void remove(const SecurityAssociation& sa) override {
        EXPECT_EQ(sas.erase({sa.to.ip, sa.spi}), 1u);
    }
    std::map<std::pair<std::string, std::uint32_t>, SecurityAssociation> sas;
    std::optional<std::size_t> refuse_after;
};

class PcscfRegister : public ::testing::Test, public Sip {
protected:
    void to_ue(Message m) override { ue_.push_back(std::move(m)); }
    void to_core(Message m) override { core_answers_.push_back(std::move(m)); }
    void to_core(Message m, const resip::Uri& next) override {
        auto& via = m->header(resip::h_Vias).front(); // the stack does this
        via.transport() = "UDP";
        via.sentHost() = "192.0.2.1";
        core_.emplace_back(std::move(m), next.toString().c_str());
    }

    void route_to_core(Message m) override { to_core(std::move(m), resip::Uri("sip:route")); }
    void to_ue(Message m, const resip::Uri& ue) override {
        to_phone_.emplace_back(std::move(m), ue.toString().c_str());
    }
    void cancel_to_core(const resip::Data&, const resip::Tokens*) override { ++cancelled_; }
    void cancel_to_ue(const resip::Data&, const resip::Tokens*) override { ++cancelled_; }
    std::deque<std::pair<Message, std::string>> to_phone_;
    int cancelled_ = 0;

    RegisterProxy::Clock::time_point now_{1h};
    FakeIpsec ipsec_;
    Associations associations_{{.own_ip = "192.0.2.1",
                                .server_port = 5062,
                                .client_ports = {5063, 5064, 5065},
                                .algorithms = {kGcm, kSha2}},
                               ipsec_};
    RegisterProxy proxy_{{.protected_port = 5062,
                          .core_uri = "sip:pcscf.test:6062",
                          .visited_network = "visited.test",
                          .network = "visited.test",
                          .icscfs = {"sip:icscf1.test", "sip:icscf2.test"},
                          .algorithms = {kGcm, kSha2}},
                         associations_,
                         *this,
                         {},
                         [this] { return now_; }};
    scscf_test::Ue phone_;
    SaEnd ports_{.spi_client = 2000, .spi_server = 2001, .port_client = 7000, .port_server = 7100};
    std::deque<Message> ue_;
    std::deque<Message> core_answers_;
    std::deque<std::pair<Message, std::string>> core_;

    Mechanisms list() const { return {offer(ports_, kSha2), offer(ports_, kSha1)}; }

    void receive(const resip::SipMessage& m,
                 std::uint16_t from,
                 std::uint16_t at,
                 const std::string& ip = kUeIp) {
        auto wire = parse(encoded(m));
        wire->setSource(resip::Tuple(resip::Data(ip), from, resip::V4, resip::UDP));
        wire->setReceivedTransportTuple(resip::Tuple("192.0.2.1", at, resip::V4, resip::UDP));
        proxy_.from_ue(std::move(wire));
    }
    Message initial() {
        auto m = phone_.request("yes"); // a UE may not claim this; the P-CSCF replaces it
        dress(*m, kUeIp, ports_.port_server, list());
        return m;
    }
    Message answer(const resip::SipMessage& challenge) {
        const auto out = usim(challenge);
        auto m = phone_.answer(challenge, {out.res.begin(), out.res.end()}, out.ik, out.ck);
        dress(*m, kUeIp, ports_.port_server, list());
        for (const auto& server : challenge.header(resip::h_SecurityServers)) {
            m->header(resip::h_SecurityVerifies).push_back(server);
        }
        return m;
    }

    std::pair<Message, std::string> forwarded() {
        if (core_.empty()) {
            ADD_FAILURE() << "nothing sent to an I-CSCF";
            return {};
        }
        auto out = std::move(core_.front());
        core_.pop_front();
        return out;
    }
    int refused() { // the answer to the UE when nothing went to the core
        EXPECT_TRUE(core_.empty());
        return ue_code();
    }
    int ue_code() {
        if (ue_.empty()) {
            return 0;
        }
        last_ = std::move(ue_.front());
        ue_.pop_front();
        return code(*last_);
    }
    Message last_;

    Message response(const resip::SipMessage& request, int status) {
        return Message(resip::Helper::makeResponse(request, status));
    }
    void from_core(const resip::SipMessage& m) { proxy_.from_core(*parse(encoded(m))); }
    void challenge(const resip::SipMessage& request, bool keys = true) {
        auto m = response(request, 401);
        resip::Auth auth;
        auth.scheme() = "Digest";
        auth.param(resip::p_realm) = resip::Data(kDomain);
        auth.param(resip::p_nonce) = resip::Data(ims_sip::make_aka_nonce({1}, {2}));
        auth.param(resip::p_algorithm) = "AKAv1-MD5";
        auth.param(resip::p_qopOptions) = "auth";
        if (keys) {
            auth.param(resip::ExtensionParameter("ck")) = "000102030405060708090a0b0c0d0e0f";
            auth.param(resip::ExtensionParameter("ik")) = "101112131415161718191a1b1c1d1e1f";
        }
        m->header(resip::h_WWWAuthenticates).push_back(auth);
        from_core(*m);
    }
    void accept(const resip::SipMessage& request, std::uint32_t expires) {
        auto m = response(request, 200);
        m->remove(resip::h_Contacts);
        if (expires != 0) {
            auto contact = request.header(resip::h_Contacts).front();
            contact.param(resip::p_expires) = expires;
            m->header(resip::h_Contacts).push_back(contact);
        }
        m->header(resip::h_ServiceRoutes)
            .push_back(resip::NameAddr(resip::Data("<sip:orig@scscf.test;lr>")));
        m->header(resip::h_PAssociatedUris)
            .push_back(resip::NameAddr(resip::Data("<" + kImpu + ">")));
        auto vector = request.header(resip::h_PChargingVector);
        vector.param(resip::p_termIoi) = "home.test";
        m->header(resip::h_PChargingVector) = vector;
        from_core(*m);
    }

    // Registers from scratch; the UE's set is then in use.
    void register_phone(std::uint32_t expires = 3600) {
        receive(*initial(), 5555, 5060);
        challenge(*forwarded().first);
        ASSERT_EQ(ue_code(), 401);
        receive(*answer(*last_), ports_.port_client, 5062);
        accept(*forwarded().first, expires);
        ASSERT_EQ(ue_code(), 200);
    }
    void next_ports() {
        ports_.spi_client += 10;
        ports_.spi_server += 10;
        ++ports_.port_client;
    }
    std::uint16_t client_port(std::uint16_t ue_port) const {
        return associations_.client_port(kUeIp, ue_port).value_or(0);
    }
    void pass(std::chrono::seconds time) {
        now_ += time;
        proxy_.tick();
    }
};

} // namespace pcscf_test
