// ADR-0824: the S-CSCF's registrar (TS 24.229 V19.7.0 5.4.1.2, 5.4.1.4, 5.4.1.5) with a scripted
// HSS and a clock the test moves.

#include <numeric>
#include <utility>

#include "ims_sip/identity.hpp"
#include "registrar.hpp"
#include "scscf_test_ue.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using namespace scscf_test;
using scscf::Assignment;

const std::string kTel = "tel:+999700000000101";
const std::string kBarred = "sip:hidden@" + kDomain;

class FakeHss : public scscf::Hss {
public:
    tl::expected<scscf::AuthVector, scscf::HssError>
    auth_vector(const std::string&, const std::optional<scscf::Resynchronisation>& r) override {
        resync = r;
        ++vectors;
        if (error) {
            return tl::unexpected(*error);
        }
        return vector();
    }
    tl::expected<void, scscf::HssError>
    assign(const std::string&, const std::string& impu, Assignment assignment) override {
        assignments.emplace_back(impu, assignment);
        if (error) {
            return tl::unexpected(*error);
        }
        return {};
    }
    tl::expected<scscf::Profile, scscf::HssError> profile(const std::string&) override {
        if (profile_error) {
            return tl::unexpected(*profile_error);
        }
        return data;
    }
    // A different vector each time, as from a real HSS.
    scscf::AuthVector vector() const {
        scscf::AuthVector v;
        const auto base = static_cast<std::uint8_t>(vectors * 16);
        std::iota(v.rand.begin(), v.rand.end(), base);
        std::iota(v.autn.begin(), v.autn.end(), static_cast<std::uint8_t>(base + 1));
        std::iota(v.ck.begin(), v.ck.end(), static_cast<std::uint8_t>(base + 2));
        std::iota(v.ik.begin(), v.ik.end(), static_cast<std::uint8_t>(base + 3));
        v.xres = {1, 0, 3, 4, 5, 6, 7, static_cast<std::uint8_t>(vectors)};
        return v;
    }

    std::optional<scscf::HssError> error;
    std::optional<scscf::HssError> profile_error;
    std::optional<scscf::Resynchronisation> resync;
    std::vector<std::pair<std::string, Assignment>> assignments;
    scscf::Profile data{.identities = {{.uri = kBarred, .display_name = "", .barred = true},
                                       {.uri = kImpu, .display_name = "Alice", .barred = false},
                                       {.uri = kTel, .display_name = "", .barred = false}},
                        .ecf = "ecf.test",
                        .ccf = "ccf.test"};
    int vectors = 0;
};

class ScscfRegistrar : public ::testing::Test {
protected:
    FakeHss hss;
    scscf::Registrar::Clock::time_point now{1h};
    scscf::RegistrarConfig config{.server_name = "sip:scscf." + kDomain,
                                  .route_uri = "sip:127.0.0.1:6060",
                                  .home_network = kDomain,
                                  .min_expires = 600s,
                                  .max_expires = 7200s,
                                  .max_users = 2};
    scscf::Registrar registrar{config, hss, [this] { return now; }};
    Ue ue;

    std::unique_ptr<resip::SipMessage> good_answer(Ue& who, const resip::SipMessage& challenge) {
        const auto v = hss.vector();
        return who.answer(challenge, v.xres, v.ik, v.ck);
    }
    std::unique_ptr<resip::SipMessage> register_fully(Ue& who) {
        const auto challenge = registrar.handle(*who.request("no"));
        EXPECT_EQ(code(*challenge), 401);
        return registrar.handle(*good_answer(who, *challenge));
    }
};

TEST_F(ScscfRegistrar, AnInitialRegisterIsChallengedWithTheHsssVector) {
    const auto r = registrar.handle(*ue.request("no"));
    ASSERT_EQ(code(*r), 401);
    const auto& www = r->header(resip::h_WWWAuthenticates).front();
    const auto v = hss.vector();
    EXPECT_EQ(www.param(resip::p_realm), resip::Data("scscf." + kDomain));
    EXPECT_EQ(std::string(www.param(resip::p_nonce).c_str()),
              ims_sip::make_aka_nonce(v.rand, v.autn));
    EXPECT_EQ(www.param(resip::p_algorithm), "AKAv1-MD5");
    EXPECT_EQ(www.param(resip::ExtensionParameter("ik")), resip::Data(aka_crypto::to_hex(v.ik)));
    EXPECT_EQ(www.param(resip::ExtensionParameter("ck")), resip::Data(aka_crypto::to_hex(v.ck)));
    const auto& charging = r->header(resip::h_PChargingVector);
    EXPECT_EQ(ims_sip::icid_value(charging), "icid-1");
    EXPECT_EQ(charging.param(resip::p_origIoi), "visited.test");
    EXPECT_EQ(charging.param(resip::p_termIoi), resip::Data(kDomain));
    EXPECT_TRUE(hss.assignments.empty());
}

TEST_F(ScscfRegistrar, ACorrectAnswerRegistersTheImplicitSet) {
    const auto r = register_fully(ue);
    ASSERT_EQ(code(*r), 200);
    ASSERT_EQ(hss.assignments.size(), 1U);
    EXPECT_EQ(hss.assignments[0], std::pair(kImpu, Assignment::kInitial));
    ASSERT_EQ(r->header(resip::h_Contacts).size(), 1U);
    EXPECT_EQ(r->header(resip::h_Contacts).front().param(resip::p_expires), 3600U);
    ASSERT_EQ(r->header(resip::h_PAssociatedUris).size(), 2U); // the barred one is not shown
    EXPECT_EQ(ims_sip::public_identity(r->header(resip::h_PAssociatedUris).front().uri()), kImpu);
    EXPECT_EQ(ims_sip::public_identity(r->header(resip::h_PAssociatedUris).back().uri()), kTel);
    ASSERT_EQ(r->header(resip::h_Paths).size(), 1U);
    const auto& route = r->header(resip::h_ServiceRoutes).front().uri();
    EXPECT_EQ(route.host(), "127.0.0.1");
    EXPECT_EQ(route.port(), 6060);
    EXPECT_TRUE(route.exists(resip::p_lr));
    EXPECT_EQ(r->header(resip::h_PChargingFunctionAddresses).value(), "ccf=ccf.test;ecf=ecf.test");

    const auto set = registrar.find(kTel);
    ASSERT_TRUE(set);
    EXPECT_EQ(set->impi, kImpi);
    EXPECT_EQ(set->path.size(), 1U);
    EXPECT_FALSE(registrar.find(kBarred));

    Ue other;
    other.impi = "other@" + kDomain;
    other.impu = "sip:" + other.impi;
    hss.data.identities = {{.uri = other.impu, .display_name = "", .barred = false}};
    const auto second = register_fully(other);
    ASSERT_EQ(code(*second), 200);
    EXPECT_NE(second->header(resip::h_ServiceRoutes).front().uri().user(), route.user());
}

TEST_F(ScscfRegistrar, AVisitedNetworkIsNotToldTheChargingFunctions) {
    const auto challenge = registrar.handle(*ue.request("no"));
    auto answer = good_answer(ue, *challenge);
    answer->header(resip::h_PVisitedNetworkIDs).front().value() = "visited.test";
    const auto r = registrar.handle(*answer);
    ASSERT_EQ(code(*r), 200);
    EXPECT_FALSE(r->exists(resip::h_PChargingFunctionAddresses));
}

TEST_F(ScscfRegistrar, AWrongAnswerIsForbiddenAndEndsTheAttempt) {
    const auto challenge = registrar.handle(*ue.request("no"));
    auto v = hss.vector();
    v.xres[0] ^= 1;
    EXPECT_EQ(code(*registrar.handle(*ue.answer(*challenge, v.xres, v.ik, v.ck))), 403);
    ASSERT_EQ(hss.assignments.size(), 1U); // TS 29.228 6.1.2.1
    EXPECT_EQ(hss.assignments[0], std::pair(kImpu, Assignment::kAuthenticationFailure));
    // The right answer to the same challenge comes too late: no guessing.
    EXPECT_EQ(code(*registrar.handle(*good_answer(ue, *challenge))), 500);
    EXPECT_EQ(registrar.registered_sets(), 0U);
}

TEST_F(ScscfRegistrar, AnAnswerUnderAnotherCallIdOrNonceIsForbidden) {
    auto challenge = registrar.handle(*ue.request("no"));
    ue.call_id = "call-2";
    EXPECT_EQ(code(*registrar.handle(*good_answer(ue, *challenge))), 403);

    challenge = registrar.handle(*ue.request("no"));
    const auto old = std::move(challenge);
    challenge = registrar.handle(*ue.request("no")); // a newer challenge replaces it
    EXPECT_EQ(code(*registrar.handle(*good_answer(ue, *old))), 403);
}

TEST_F(ScscfRegistrar, AClaimOfProtectionWithoutAChallengeRegistersNobody) {
    EXPECT_EQ(code(*registrar.handle(*ue.request("yes"))), 500);
    EXPECT_EQ(code(*registrar.handle(*ue.request("tls-yes"))), 403);
    EXPECT_EQ(registrar.registered_sets(), 0U);
}

TEST_F(ScscfRegistrar, AChallengeLapsesAfterFourMinutes) {
    const auto challenge = registrar.handle(*ue.request("no"));
    now += 240s;
    EXPECT_EQ(code(*registrar.handle(*good_answer(ue, *challenge))), 500);
    EXPECT_TRUE(hss.assignments.empty());
    EXPECT_EQ(registrar.expire(), 0U); // no registration ended, but the HSS stops waiting
    ASSERT_EQ(hss.assignments.size(), 1U);
    EXPECT_EQ(hss.assignments[0], std::pair(kImpu, Assignment::kAuthenticationTimeout));
}

TEST_F(ScscfRegistrar, AutsResynchronisesWithTheStoredRandTwiceAtMost) {
    auto challenge = registrar.handle(*ue.request("no"));
    ims_sip::Auts auts{};
    std::iota(auts.begin(), auts.end(), std::uint8_t{0});
    for (int round = 0; round < 2; ++round) {
        const auto rand = hss.vector().rand;
        auto m = ue.request(round == 0 ? "yes" : "no");
        m->header(resip::h_Authorizations).front().param(resip::ExtensionParameter("auts")) =
            resip::Data(ims_sip::format_auts(auts));
        challenge = registrar.handle(*m);
        ASSERT_EQ(code(*challenge), 401) << round;
        ASSERT_TRUE(hss.resync);
        EXPECT_EQ(hss.resync->rand, rand);
        EXPECT_EQ(hss.resync->auts, auts);
    }
    auto m = ue.request("yes");
    m->header(resip::h_Authorizations).front().param(resip::ExtensionParameter("auts")) =
        resip::Data(ims_sip::format_auts(auts));
    EXPECT_EQ(code(*registrar.handle(*m)), 403);
    EXPECT_EQ(hss.vectors, 3);
    EXPECT_EQ(hss.assignments.back(), std::pair(kImpu, Assignment::kAuthenticationFailure));
}

TEST_F(ScscfRegistrar, AkaV2Sha256IsUsedWhenTheUeAsksForIt) {
    auto m = ue.request("no");
    m->header(resip::h_Authorizations).front().param(resip::p_algorithm) = "AKAv2-SHA-256";
    const auto challenge = registrar.handle(*m);
    ASSERT_EQ(code(*challenge), 401);
    EXPECT_EQ(challenge->header(resip::h_WWWAuthenticates).front().param(resip::p_algorithm),
              "AKAv2-SHA-256");
    EXPECT_EQ(code(*registrar.handle(*good_answer(ue, *challenge))), 200);
}

TEST_F(ScscfRegistrar, AProtectedReRegistrationRefreshesWithoutTheHss) {
    const auto first = register_fully(ue);
    now += 1800s;
    ue.expires = 7200;
    const auto r = registrar.handle(*ue.request("yes"));
    ASSERT_EQ(code(*r), 200);
    EXPECT_EQ(hss.assignments.size(), 1U);
    EXPECT_EQ(hss.vectors, 1);
    EXPECT_EQ(registrar.registered_sets(), 1U);
    EXPECT_EQ(r->header(resip::h_ServiceRoutes).front().uri().user(),
              first->header(resip::h_ServiceRoutes).front().uri().user());
    now += 7199s;
    EXPECT_TRUE(registrar.find(kImpu));
}

TEST_F(ScscfRegistrar, ANewContactNeedsANewAuthenticationAndReplacesTheOldOne) {
    register_fully(ue);
    ue.contact = "sip:ue@192.0.2.99:5090";
    EXPECT_EQ(code(*registrar.handle(*ue.request("yes"))), 403);
    ue.call_id = "call-2";
    ASSERT_EQ(code(*register_fully(ue)), 200);
    EXPECT_EQ(registrar.registered_sets(), 1U);
    EXPECT_EQ(registrar.find(kImpu)->contact.uri().host(), "192.0.2.99");
    EXPECT_EQ(hss.assignments.back(), std::pair(kImpu, Assignment::kReRegistration));
}

TEST_F(ScscfRegistrar, ExpiryIsBoundedOnBothSides) {
    const auto challenge = registrar.handle(*ue.request("no"));
    ue.expires = 599;
    const auto brief = registrar.handle(*good_answer(ue, *challenge));
    ASSERT_EQ(code(*brief), 423);
    EXPECT_EQ(brief->header(resip::h_MinExpires).value(), 600U);
    ue.expires = 600000;
    const auto r = register_fully(ue);
    ASSERT_EQ(code(*r), 200);
    EXPECT_EQ(r->header(resip::h_Contacts).front().param(resip::p_expires), 7200U);
}

TEST_F(ScscfRegistrar, TheUserDeregistersOneContactOrAll) {
    for (const std::string contact : {"sip:ue@192.0.2.10:5090", "*"}) {
        ue.contact = "sip:ue@192.0.2.10:5090";
        ue.expires = 3600;
        register_fully(ue);
        ue.contact = contact;
        ue.expires = 0;
        const auto r = registrar.handle(*ue.request("yes"));
        ASSERT_EQ(code(*r), 200) << contact;
        EXPECT_EQ(r->header(resip::h_Contacts).front().param(resip::p_expires), 0U);
        EXPECT_FALSE(r->exists(resip::h_ServiceRoutes));
        EXPECT_EQ(hss.assignments.back(), std::pair(kImpu, Assignment::kUserDeregistration));
        EXPECT_FALSE(registrar.find(kTel));
        EXPECT_EQ(registrar.registered_sets(), 0U);
    }
}

TEST_F(ScscfRegistrar, DeregisteringAnUnknownContactIs481) {
    register_fully(ue);
    ue.contact = "sip:ue@192.0.2.99:5090";
    ue.expires = 0;
    EXPECT_EQ(code(*registrar.handle(*ue.request("yes"))), 481);
    EXPECT_TRUE(registrar.find(kImpu));
}

TEST_F(ScscfRegistrar, AnExpiredRegistrationEndsAtTheHssToo) {
    register_fully(ue);
    now += 3599s;
    EXPECT_EQ(registrar.expire(), 0U);
    now += 1s;
    EXPECT_FALSE(registrar.find(kImpu)); // at once, before the sweep
    EXPECT_EQ(registrar.expire(), 1U);
    EXPECT_EQ(hss.assignments.back(), std::pair(kBarred, Assignment::kTimeoutDeregistration));
    EXPECT_EQ(registrar.registered_sets(), 0U);
}

TEST_F(ScscfRegistrar, ALapsedSetIsNotStoredTwiceWhenTheUserReturnsBeforeTheSweep) {
    register_fully(ue);
    now += 3600s;
    ue.call_id = "call-2";
    ASSERT_EQ(code(*register_fully(ue)), 200);
    EXPECT_EQ(registrar.registered_sets(), 1U);
    EXPECT_EQ(registrar.expire(), 0U);
    EXPECT_TRUE(registrar.find(kImpu));
}

TEST_F(ScscfRegistrar, TheHssEndsARegistration) {
    register_fully(ue);
    EXPECT_EQ(registrar.deregistered_by_hss({"nobody@" + kDomain}), 0U);
    EXPECT_EQ(registrar.deregistered_by_hss({kImpi}), 1U);
    EXPECT_FALSE(registrar.find(kImpu));
    EXPECT_EQ(hss.assignments.size(), 1U); // the HSS already knows
}

TEST_F(ScscfRegistrar, HssFailuresAreToldApart) {
    hss.error = scscf::HssError{.refused = true, .detail = "USER_NOT_FOUND"};
    EXPECT_EQ(code(*registrar.handle(*ue.request("no"))), 403);
    hss.error = scscf::HssError{.refused = false, .detail = "timeout"};
    EXPECT_EQ(code(*registrar.handle(*ue.request("no"))), 500);
    hss.error.reset();

    const auto challenge = registrar.handle(*ue.request("no"));
    hss.profile_error = scscf::HssError{.refused = false, .detail = "timeout"};
    EXPECT_EQ(code(*registrar.handle(*good_answer(ue, *challenge))), 500);
    EXPECT_EQ(hss.assignments.back(), std::pair(kImpu, Assignment::kUserDeregistration)); // undone
    EXPECT_EQ(registrar.registered_sets(), 0U);
}

TEST_F(ScscfRegistrar, MalformedRequestsAreRefused) {
    auto m = ue.request("no");
    m->remove(resip::h_Authorizations);
    EXPECT_EQ(code(*registrar.handle(*m)), 403);
    m = ue.request("no");
    m->header(resip::h_Authorizations).front().remove(resip::p_username);
    EXPECT_EQ(code(*registrar.handle(*m)), 400);
    m = ue.request("no");
    m->remove(resip::h_Contacts);
    EXPECT_EQ(code(*registrar.handle(*m)), 400);
    ue.contact = "*"; // without Expires: 0
    EXPECT_EQ(code(*registrar.handle(*ue.request("no"))), 400);
    EXPECT_EQ(hss.vectors, 0);
}

TEST_F(ScscfRegistrar, TheNumberOfUsersIsBounded) {
    for (int i = 0; i < 3; ++i) {
        Ue many;
        many.impi = std::to_string(i) + "@" + kDomain;
        many.impu = "sip:" + many.impi;
        EXPECT_EQ(code(*registrar.handle(*many.request("no"))), i < 2 ? 401 : 503);
    }
    now += 240s;
    registrar.expire();
    EXPECT_EQ(code(*registrar.handle(*ue.request("no"))), 401);
}

TEST(ScscfPublicIdentity, DropsPortParametersAndCase) {
    EXPECT_EQ(ims_sip::public_identity(resip::Uri("sip:Bob@IMS.Test:5070;user=phone")),
              "sip:Bob@ims.test");
    EXPECT_EQ(ims_sip::public_identity(resip::Uri("sips:bob@ims.test")), "sip:bob@ims.test");
    EXPECT_EQ(ims_sip::public_identity(resip::Uri("tel:+123;phone-context=x")), "tel:+123");
    EXPECT_TRUE(ims_sip::public_identity(resip::Uri("http:ims.test")).empty());
}

} // namespace
