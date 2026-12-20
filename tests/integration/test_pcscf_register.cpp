// ADR-0831: the P-CSCF's registration logic, its security agreement and its table of security
// associations, with a scripted I-CSCF and no kernel (TS 24.229 5.2.2, TS 33.203 clause 7).

#include <deque>
#include <map>
#include <set>

#include "associations.hpp"
#include "pcscf_test_ue.hpp"
#include "register_proxy.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using namespace pcscf;
using namespace pcscf_test;
using scscf_test::code;
using scscf_test::kDomain;
using scscf_test::kImpi;
using scscf_test::kImpu;

const Algorithms kGcm{.integrity = "null", .encryption = "aes-gcm-us"};
const Algorithms kSha2{.integrity = "hmac-sha2-256-128", .encryption = "null"};
const Algorithms kSha1{.integrity = "hmac-sha-1-96", .encryption = "aes-cbc"};
constexpr auto kUeIp = "192.0.2.10";

std::string hex(const std::vector<std::uint8_t>& bytes) {
    return aka_crypto::to_hex(bytes);
}

// The expected values come from a separate HMAC-SHA-256 calculation over the S of annex I.
TEST(PcscfEspKeys, FollowAnnexI) {
    const auto ck = *aka_crypto::from_hex<16>("000102030405060708090a0b0c0d0e0f");
    const auto ik = *aka_crypto::from_hex<16>("101112131415161718191a1b1c1d1e1f");
    const auto keys = [&](const char* alg, const char* ealg, bool to_ue = false, bool srv = false) {
        return *esp_keys({.integrity = alg, .encryption = ealg}, ck, ik, to_ue, srv);
    };
    EXPECT_EQ(hex(keys("hmac-sha2-256-128", "null").integrity),
              "613ace97911f126b47be31fa5e53f704f0c4d1f9f4f9e642cc6e33ea8bae5155");
    EXPECT_EQ(hex(keys("hmac-sha-1-96", "aes-cbc").integrity),
              "101112131415161718191a1b1c1d1e1f00000000");
    EXPECT_EQ(hex(keys("hmac-sha-1-96", "aes-cbc").encryption), "000102030405060708090a0b0c0d0e0f");
    EXPECT_EQ(hex(keys("aes-gmac", "null", true, true).integrity),
              "101112131415161718191a1b1c1d1e1f7040f6a2");
    EXPECT_EQ(hex(keys("null", "aes-gcm", true, true).encryption),
              "000102030405060708090a0b0c0d0e0f99ca2318");
    // "-us": the last bit for the direction, the one before it for the sender's port role.
    EXPECT_EQ(hex(keys("null", "aes-gcm-us").encryption),
              "000102030405060708090a0b0c0d0e0f99ca2318");
    EXPECT_EQ(hex(keys("null", "aes-gcm-us", true).encryption),
              "000102030405060708090a0b0c0d0e0f99ca2319");
    EXPECT_EQ(hex(keys("null", "aes-gcm-us", false, true).encryption),
              "000102030405060708090a0b0c0d0e0f99ca231a");
    EXPECT_FALSE(esp_keys({.integrity = "null", .encryption = "null"}, ck, ik, false, false));
    EXPECT_FALSE(
        esp_keys({.integrity = "hmac-md5-96", .encryption = "null"}, ck, ik, false, false));
}

TEST(PcscfSecAgree, TakesItsOwnPreferenceAndOnlyUsableOffers) {
    const SaEnd ue{
        .spi_client = 1000, .spi_server = 1001, .port_client = 6000, .port_server = 6001};
    const std::vector<Algorithms> own{kGcm, kSha2, kSha1};
    const auto agreed = agree(own, {offer(ue, kSha1), offer(ue, kSha2)});
    ASSERT_TRUE(agreed);
    EXPECT_EQ(agreed->algorithms, kSha2);
    EXPECT_EQ(agreed->ue, ue);

    auto plain = offer(ue, kSha2); // annex H: ESP, transport mode and no encryption are defaults
    for (const auto* name : {"prot", "mod", "ealg"}) {
        plain.parameters.erase(name);
    }
    EXPECT_TRUE(agree(own, {plain}));
    const std::vector<std::pair<std::string, std::string>> bad{{"prot", "ah"},
                                                               {"mod", "tun"},
                                                               {"spi-c", "255"},
                                                               {"spi-c", "1001"},
                                                               {"spi-c", "4294967296"},
                                                               {"port-s", "5060"},
                                                               {"port-s", "6000"},
                                                               {"port-c", "0"},
                                                               {"port-c", "x"}};
    for (const auto& [name, value] : bad) {
        auto wrong = offer(ue, kSha2);
        wrong.parameters[name] = value;
        EXPECT_FALSE(agree(own, {wrong})) << name << '=' << value;
    }
}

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
    void from_core(const resip::SipMessage& m) { proxy_.from_core(parse(encoded(m)), true); }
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

TEST_F(PcscfRegister, ForwardsAnUnprotectedRegisterWithItsOwnHeaders) {
    auto m = initial();
    m->header(resip::h_PChargingVector) = *ims_sip::make_charging_vector("forged", "", "evil.test");
    m->header(resip::h_Vias).front().param(resip::p_rport);
    receive(*m, 5555, 5060);
    const auto [out, next] = forwarded();
    EXPECT_EQ(next, "sip:icscf1.test");
    EXPECT_FALSE(out->exists(resip::h_SecurityClients));
    EXPECT_FALSE(out->exists(resip::h_ProxyRequires));
    ASSERT_EQ(out->header(resip::h_Requires).size(), 1u);
    EXPECT_EQ(out->header(resip::h_Requires).front().value(), "path");
    EXPECT_EQ(out->header(resip::h_MaxForwards).value(), 68u);
    ASSERT_EQ(out->header(resip::h_Paths).size(), 1u);
    const auto path = out->header(resip::h_Paths).front().uri();
    EXPECT_EQ(path.host(), "pcscf.test");
    EXPECT_EQ(path.user().size(), 32u);
    EXPECT_TRUE(path.exists(resip::p_lr));
    EXPECT_TRUE(path.exists(resip::p_ob));
    EXPECT_EQ(out->header(resip::h_PVisitedNetworkIDs).size(), 1u);
    EXPECT_EQ(out->header(resip::h_PVisitedNetworkIDs).front().value(), "visited.test");
    const auto& vector = out->header(resip::h_PChargingVector);
    EXPECT_NE(ims_sip::icid_value(vector), "forged");
    EXPECT_EQ(vector.param(resip::p_origIoi), "visited.test");
    EXPECT_FALSE(vector.exists(resip::p_termIoi));
    const resip::ExtensionParameter integrity("integrity-protected");
    EXPECT_EQ(out->header(resip::h_Authorizations).front().param(integrity), "no");
    ASSERT_EQ(out->header(resip::h_Vias).size(), 2u);
    const auto& via = out->header(resip::h_Vias).back();
    EXPECT_EQ(via.param(resip::p_received), kUeIp);
    EXPECT_EQ(via.param(resip::p_rport).port(), 5555);
}

TEST_F(PcscfRegister, RefusesWhatItCannotProtect) {
    auto m = initial();
    m->remove(resip::h_ProxyRequires);
    receive(*m, 5555, 5060);
    EXPECT_EQ(refused(), 421);
    EXPECT_EQ(last_->header(resip::h_Requires).front().value(), "sec-agree");

    m = initial();
    m->remove(resip::h_SecurityClients);
    receive(*m, 5555, 5060);
    EXPECT_EQ(refused(), 400);

    m = initial();
    m->remove(resip::h_SecurityClients);
    m->header(resip::h_SecurityClients).push_back(to_token(offer(ports_, kSha1)));
    receive(*m, 5555, 5060);
    EXPECT_EQ(refused(), 488) << "this P-CSCF does not have HMAC-SHA-1 configured";

    m = initial();
    m->header(resip::h_ProxyRequires).push_back(resip::Token("other"));
    receive(*m, 5555, 5060);
    EXPECT_EQ(refused(), 420);
    ASSERT_EQ(last_->header(resip::h_Unsupporteds).size(), 1u);
    EXPECT_EQ(last_->header(resip::h_Unsupporteds).front().value(), "other");

    m = initial();
    m->remove(resip::h_Authorizations);
    receive(*m, 5555, 5060);
    EXPECT_EQ(refused(), 403);

    m = initial();
    m->header(resip::h_RequestLine).method() = resip::MESSAGE;
    m->header(resip::h_CSeq).method() = resip::MESSAGE;
    receive(*m, 5555, 5060);
    EXPECT_EQ(refused(), 403) << "33.203 7.1: only a REGISTER may come unprotected";
    receive(*initial(), 5555, 5062);
    EXPECT_EQ(refused(), 403) << "no security association";
}

TEST_F(PcscfRegister, KeepsTheKeysAndSetsUpFourAssociations) {
    receive(*initial(), 5555, 5060);
    challenge(*forwarded().first);
    ASSERT_EQ(ue_code(), 401);
    const auto& auth = last_->header(resip::h_WWWAuthenticates).front();
    EXPECT_FALSE(auth.exists(resip::ExtensionParameter("ck")));
    EXPECT_FALSE(auth.exists(resip::ExtensionParameter("ik")));
    EXPECT_FALSE(last_->exists(resip::h_PChargingVector));
    const auto servers = parse_mechanisms(last_->header(resip::h_SecurityServers));
    ASSERT_EQ(servers.size(), 2u) << "the whole static list, whatever the UE offered";
    const auto own = agree({kSha2}, servers);
    ASSERT_TRUE(own);
    EXPECT_EQ(own->ue.port_server, 5062);
    EXPECT_EQ(own->ue.port_client, 5063);

    ASSERT_EQ(ipsec_.sas.size(), 4u);
    const auto check = [&](const std::string& to, std::uint32_t spi, int from_port, int to_port) {
        const auto& sa = ipsec_.sas.at({to, spi});
        EXPECT_EQ(sa.from.port, from_port);
        EXPECT_EQ(sa.to.port, to_port);
        EXPECT_EQ(sa.inbound, to == "192.0.2.1");
        EXPECT_EQ(sa.algorithms, kSha2);
        EXPECT_EQ(hex(sa.keys.integrity),
                  "613ace97911f126b47be31fa5e53f704f0c4d1f9f4f9e642cc6e33ea8bae5155");
    };
    check("192.0.2.1", own->ue.spi_server, 7000, 5062);
    check("192.0.2.1", own->ue.spi_client, 7100, 5063);
    check(kUeIp, 2001, 5063, 7100);
    check(kUeIp, 2000, 5062, 7000);

    pass(241s); // the UE never answers
    EXPECT_TRUE(ipsec_.sas.empty());
}

TEST_F(PcscfRegister, AChallengeWithoutKeysOrWithoutTheKernelIsNotPassedOn) {
    receive(*initial(), 5555, 5060);
    challenge(*forwarded().first, false);
    EXPECT_EQ(ue_code(), 500);
    ipsec_.refuse_after = 2;
    receive(*initial(), 5555, 5060);
    challenge(*forwarded().first);
    EXPECT_EQ(ue_code(), 503);
    EXPECT_TRUE(ipsec_.sas.empty()) << "the two that were set up must go again";
}

TEST_F(PcscfRegister, RegistersOverTheNewAssociations) {
    receive(*initial(), 5555, 5060);
    auto first = forwarded().first;
    const auto path = first->header(resip::h_Paths).front().uri();
    challenge(*first);
    ASSERT_EQ(ue_code(), 401);
    receive(*answer(*last_), 7000, 5062);
    const auto out = forwarded().first;
    ASSERT_TRUE(out);
    EXPECT_EQ(out->header(resip::h_Authorizations)
                  .front()
                  .param(resip::ExtensionParameter("integrity-protected")),
              "yes");
    EXPECT_FALSE(out->exists(resip::h_SecurityVerifies));
    EXPECT_FALSE(out->exists(resip::h_SecurityClients));
    EXPECT_EQ(out->header(resip::h_Paths).front().uri(), path) << "one URI for a registration";
    accept(*out, 600);
    ASSERT_EQ(ue_code(), 200);
    EXPECT_TRUE(last_->exists(resip::h_ServiceRoutes));
    EXPECT_FALSE(last_->exists(resip::h_PChargingVector));

    const auto r = proxy_.registration(kImpi, kUeIp);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->flow_token, path.user().c_str());
    EXPECT_EQ(r->home_network, "home.test");
    EXPECT_EQ(r->service_route.front().uri().host(), "scscf.test");
    ASSERT_TRUE(r->identities.contains(kImpu));
    EXPECT_EQ(r->identities.at(kImpu).associated.size(), 1u);

    pass(629s); // the registration plus 30 s
    EXPECT_FALSE(proxy_.registration(kImpi, kUeIp));
    EXPECT_EQ(ipsec_.sas.size(), 4u);
    pass(2s);
    EXPECT_TRUE(ipsec_.sas.empty());
}

TEST_F(PcscfRegister, NoticesAChangedAgreement) {
    receive(*initial(), 5555, 5060);
    challenge(*forwarded().first);
    ASSERT_EQ(ue_code(), 401);
    const auto challenge_message = std::move(last_);

    auto m = answer(*challenge_message);
    m->header(resip::h_SecurityVerifies).pop_front(); // the strongest proposal was taken away
    receive(*m, 7000, 5062);
    EXPECT_EQ(refused(), 494);
    m = answer(*challenge_message);
    m->header(resip::h_SecurityClients).pop_back();
    receive(*m, 7000, 5062);
    EXPECT_EQ(refused(), 494);
    m = answer(*challenge_message);
    m->remove(resip::h_SecurityVerifies);
    receive(*m, 7000, 5062);
    EXPECT_EQ(refused(), 400);
    m = answer(*challenge_message);
    m->header(resip::h_Authorizations).front().param(resip::p_username) = "other@ims.test";
    receive(*m, 7000, 5062);
    EXPECT_EQ(refused(), 403);
    m = answer(*challenge_message);
    m->header(resip::h_Vias).front().sentHost() = "192.0.2.99";
    receive(*m, 7000, 5062);
    EXPECT_EQ(refused(), 400);
    m = answer(*challenge_message);
    m->header(resip::h_Authorizations).front().param(resip::p_response) = "";
    receive(*m, 7000, 5062);
    EXPECT_EQ(forwarded()
                  .first->header(resip::h_Authorizations)
                  .front()
                  .param(resip::ExtensionParameter("integrity-protected")),
              "no")
        << "5.2.2.2 item 1: nothing answers the challenge";
}

TEST_F(PcscfRegister, ReauthenticationKeepsTheOldAssociationsUntilTheNewOnesAreUsed) {
    register_phone();
    const auto old_client = ports_.port_client;
    EXPECT_EQ(client_port(old_client), 5063);

    next_ports();
    receive(*initial(), old_client, 5062);
    auto out = forwarded().first;
    EXPECT_EQ(out->header(resip::h_Authorizations)
                  .front()
                  .param(resip::ExtensionParameter("integrity-protected")),
              "yes");
    challenge(*out);
    ASSERT_EQ(ue_code(), 401);
    EXPECT_EQ(ipsec_.sas.size(), 8u);
    EXPECT_EQ(client_port(ports_.port_client), 5064) << "33.203 7.4: the client port changes";
    receive(*answer(*last_), ports_.port_client, 5062);
    accept(*forwarded().first, 3600);
    ASSERT_EQ(ue_code(), 200);
    pass(100s);
    EXPECT_EQ(ipsec_.sas.size(), 8u) << "the new set is not in use yet";

    auto other = initial();
    other->header(resip::h_RequestLine).method() = resip::MESSAGE;
    other->header(resip::h_CSeq).method() = resip::MESSAGE;
    receive(*other, ports_.port_client, 5062);
    EXPECT_EQ(refused(), 501);
    pass(31s);
    EXPECT_EQ(ipsec_.sas.size(), 8u) << "running transactions may still use the old set";
    pass(2s);
    EXPECT_EQ(ipsec_.sas.size(), 4u);
    EXPECT_EQ(client_port(old_client), 0);
    EXPECT_EQ(proxy_.registrations(), 1u);
}

TEST_F(PcscfRegister, AReauthenticationMustKeepTheServerPortAndChangeTheClientPort) {
    register_phone();
    const auto client = ports_.port_client;
    ports_.spi_client += 10;
    ports_.spi_server += 10;
    receive(*initial(), client, 5062);
    EXPECT_EQ(refused(), 400);
    ++ports_.port_client;
    ++ports_.port_server;
    receive(*initial(), client, 5062);
    EXPECT_EQ(refused(), 400);
}

TEST_F(PcscfRegister, AnUnprotectedRegisterReplacesEverythingOnceItSucceeds) {
    register_phone();
    const auto old_client = ports_.port_client;
    next_ports(); // the UE lost its associations
    receive(*initial(), 5555, 5060);
    challenge(*forwarded().first);
    ASSERT_EQ(ue_code(), 401);
    EXPECT_EQ(client_port(old_client), 5063) << "anyone can send an unprotected REGISTER";
    receive(*answer(*last_), ports_.port_client, 5062);
    accept(*forwarded().first, 3600);
    EXPECT_EQ(ue_code(), 200);
    EXPECT_EQ(client_port(old_client), 0);
    EXPECT_EQ(ipsec_.sas.size(), 4u);
}

TEST_F(PcscfRegister, AFailedAuthenticationEndsTheNewAssociations) {
    receive(*initial(), 5555, 5060);
    challenge(*forwarded().first);
    ASSERT_EQ(ue_code(), 401);
    receive(*answer(*last_), 7000, 5062);
    from_core(*response(*forwarded().first, 403));
    EXPECT_EQ(ue_code(), 403);
    EXPECT_EQ(ipsec_.sas.size(), 4u) << "the 403 itself goes out protected";
    pass(33s);
    EXPECT_TRUE(ipsec_.sas.empty());
}

TEST_F(PcscfRegister, DeregistrationRemovesTheAssociationsAfterTheAnswer) {
    register_phone();
    const auto client = ports_.port_client;
    next_ports();
    phone_.expires = 0;
    receive(*initial(), client, 5062);
    accept(*forwarded().first, 0);
    EXPECT_EQ(ue_code(), 200);
    EXPECT_EQ(proxy_.registrations(), 0u);
    EXPECT_EQ(ipsec_.sas.size(), 4u);
    pass(33s);
    EXPECT_TRUE(ipsec_.sas.empty());
}

TEST_F(PcscfRegister, TriesAnotherIcscfAndThenGivesUp) {
    receive(*initial(), 5555, 5060);
    auto [first, next] = forwarded();
    EXPECT_EQ(next, "sip:icscf1.test");
    from_core(*response(*first, 480));
    auto [second, other] = forwarded();
    EXPECT_EQ(other, "sip:icscf2.test");
    EXPECT_EQ(second->header(resip::h_Vias).size(), 2u);
    pass(9s); // silence
    EXPECT_EQ(refused(), 504);
    from_core(*response(*second, 200));
    EXPECT_EQ(ue_code(), 0) << "too late";
}

TEST_F(PcscfRegister, RefusesRequestsFromTheCoreItCannotServeYet) {
    auto m = phone_.request("");
    m->header(resip::h_RequestLine).method() = resip::MESSAGE;
    m->header(resip::h_CSeq).method() = resip::MESSAGE;
    m->header(resip::h_Vias).front().transport() = "UDP";
    m->header(resip::h_Vias).front().sentHost() = "scscf.test";
    proxy_.from_core(parse(encoded(*m)), true);
    proxy_.from_core(parse(encoded(*m)), false);
    ASSERT_EQ(core_answers_.size(), 2u);
    EXPECT_EQ(code(*core_answers_[0]), 501);
    EXPECT_EQ(code(*core_answers_[1]), 403);
}

} // namespace
