// The HSS's IMS registration state (ADR-0819), per TS 29.562 V19.6.0 5.2.2 and the HSS behaviour of
// TS 29.228 V19.2.0 6.1.1.1 (authorize), 6.1.2.1 (registration), 6.3.1 (authentication). No
// processes.
#include "ims_store.hpp"

#include <gtest/gtest.h>

namespace {
using hss::ImsError;
using hss::ImsState;
using nlohmann::json;

constexpr const char* kPhone = "phone@ims.example.org";
constexpr const char* kTablet = "tablet@ims.example.org";
constexpr const char* kSip = "sip:alice@ims.example.org";
constexpr const char* kTel = "tel:+999700000101";               // same set as kSip, barred
constexpr const char* kWork = "sip:alice.work@ims.example.org"; // second set, phone only
constexpr const char* kHome = "ims.example.org";
constexpr const char* kS1 = "sip:scscf1.ims.example.org";
constexpr const char* kS2 = "sip:scscf2.ims.example.org";

json config() {
    return {{"privateIdentities",
             json::array({{{"impi", kPhone}, {"imsi", "999700000000101"}},
                          {{"impi", kTablet}, {"imsi", "999700000000102"}}})},
            {"implicitRegistrationSets",
             json::array({{{"publicIdentities",
                            json::array({{{"impu", kTel}, {"barred", true}}, {{"impu", kSip}}})},
                           {"profile", json::object()}},
                          {{"publicIdentities", json::array({{{"impu", kWork}}})},
                           {"privateIdentities", json::array({kPhone})},
                           {"profile", json::object()}}})},
            {"allowedVisitedNetworks", json::array({kHome})},
            {"scscfSelectionAssistanceInfo", {{"scscfNames", json::array({kS1})}}}};
}

json reg(const char* type, const char* impi = kPhone, const char* server = kS1) {
    return {{"impi", impi},
            {"imsRegistrationType", type},
            {"cscfServerName", server},
            {"deregCallbackUri", server == std::string(kS1) ? "https://s1/d" : "https://s2/d"}};
}

std::string pu(const char* impu) {
    return std::string("impu-") + impu;
}

class HssImsStore : public ::testing::Test {
protected:
    hss::ImsStore store_ =
        hss::ImsStore::create({hss::parse_ims_subscription(config()).value()}).value();
    ImsState state(const char* impu) { return store_.view(pu(impu))->state; }
    ImsError error_of(const std::string& id, const json& r) {
        const auto out = store_.put_registration(id, r);
        EXPECT_FALSE(out);
        return out ? ImsError::DataNotFound : out.error().error;
    }
};

TEST_F(HssImsStore, AuthorizeGivesSelectionInfoFirstAndTheAssignedServerAfterwards) {
    auto a = store_.authorize(kSip, kPhone, false, kHome, false);
    ASSERT_TRUE(a);
    EXPECT_FALSE(a->subsequent);
    EXPECT_EQ(a->scscf_selection.at("scscfNames").at(0), kS1);
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION")));
    // 6.1.1.1 step 6: the name also serves the subscription's other identities.
    a = store_.authorize(kWork, kPhone, false, kHome, false);
    ASSERT_TRUE(a);
    EXPECT_TRUE(a->subsequent);
    EXPECT_EQ(a->scscf_name, kS1);
}

TEST_F(HssImsStore, AuthorizeRefusals) {
    const auto error = [&](const char* impu, const char* impi, bool dereg, const char* vn) {
        const auto a = store_.authorize(impu, impi, dereg, vn, false);
        EXPECT_FALSE(a);
        return a ? ImsError::DataNotFound : a.error().error;
    };
    EXPECT_EQ(error("sip:bob@example.org", kPhone, false, kHome), ImsError::UserNotFound);
    EXPECT_EQ(error(kSip, "other@example.org", false, kHome), ImsError::UserNotFound);
    EXPECT_EQ(error(kWork, kTablet, false, kHome), ImsError::IdentitiesDoNotMatch);
    EXPECT_EQ(error(kSip, kPhone, false, "visited.example.org"), ImsError::NotAuthorized);
    EXPECT_EQ(error(kSip, kPhone, true, kHome), ImsError::NotAuthorized);
    EXPECT_TRUE(store_.authorize(kSip, kPhone, false, "visited.example.org", true)); // emergency
    // Step 4: barred, but another identity of the set is not.
    EXPECT_TRUE(store_.authorize(kTel, kPhone, false, kHome, false));
}

TEST_F(HssImsStore, ASetIsRegisteredUntilItsLastDeviceLeaves) {
    EXPECT_EQ(*store_.begin_authentication(kPhone, kS1, false), "999700000000101");
    EXPECT_EQ(state(kSip), ImsState::AuthenticationPending);
    auto r = store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION"));
    ASSERT_TRUE(r);
    EXPECT_TRUE(r->created);
    EXPECT_EQ(r->changed, (std::vector<std::string>{kTel, kSip}));
    EXPECT_EQ(state(kTel), ImsState::Registered);
    EXPECT_EQ(state(kWork), ImsState::AuthenticationPending);
    r = store_.put_registration(pu(kSip), reg("RE_REGISTRATION"));
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->created);
    EXPECT_TRUE(r->changed.empty());
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION", kTablet)));

    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("USER_DEREGISTRATION", kTablet)));
    EXPECT_EQ(state(kSip), ImsState::Registered); // the phone is still there
    // 5.2.2.4.2: the private identity leaves every set.
    ASSERT_TRUE(store_.put_registration(std::string("impi-") + kPhone, reg("USER_DEREGISTRATION")));
    EXPECT_EQ(state(kSip), ImsState::NotRegistered);
    EXPECT_EQ(state(kWork), ImsState::NotRegistered);
    EXPECT_TRUE(store_.view(pu(kSip))->scscf_name.empty());
}

TEST_F(HssImsStore, AnotherServerNeedsTheReselectionIndicator) {
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION")));
    const auto refused =
        store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION", kPhone, kS2));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().error, ImsError::IdentityAlreadyRegistered);
    EXPECT_EQ(refused.error().current_scscf, kS1);
    EXPECT_EQ(error_of(pu(kSip), reg("USER_DEREGISTRATION", kPhone, kS2)),
              ImsError::IdentityAlreadyRegistered);

    auto reselect = reg("INITIAL_REGISTRATION", kPhone, kS2);
    reselect["scscfReselectionIndicator"] = true;
    const auto moved = store_.put_registration(pu(kSip), reselect);
    ASSERT_TRUE(moved);
    ASSERT_EQ(moved->notices.size(), 1U);
    EXPECT_EQ(moved->notices[0].callback_uri, "https://s1/d");
    EXPECT_EQ(moved->notices[0].impi, kPhone);
    EXPECT_EQ(moved->notices[0].reason_code, "NEW_SERVER_ASSIGNED");
    EXPECT_EQ(store_.view(pu(kSip))->scscf_name, kS2);

    // The old server's registrations of the other sets end too, and are reported as changed.
    ASSERT_TRUE(store_.put_registration(pu(kWork), reg("INITIAL_REGISTRATION", kPhone, kS2)));
    auto back = reg("INITIAL_REGISTRATION");
    back["scscfReselectionIndicator"] = true;
    const auto returned = store_.put_registration(pu(kSip), back);
    ASSERT_TRUE(returned);
    EXPECT_EQ(returned->notices.size(), 2U);
    EXPECT_EQ(returned->changed, std::vector<std::string>{kWork});
    EXPECT_EQ(state(kWork), ImsState::NotRegistered);
}

TEST_F(HssImsStore, RegistrationTypeAndIdentityErrors) {
    EXPECT_EQ(error_of(std::string("impi-") + kPhone, reg("INITIAL_REGISTRATION")),
              ImsError::ErrorInRegistrationType);
    EXPECT_EQ(error_of(pu(kSip), reg("SOMETHING_ELSE")), ImsError::ErrorInRegistrationType);
    EXPECT_EQ(error_of(pu(kWork), reg("INITIAL_REGISTRATION", kTablet)),
              ImsError::IdentitiesDoNotMatch);
    auto anonymous = reg("INITIAL_REGISTRATION");
    anonymous.erase("impi");
    EXPECT_EQ(error_of(pu(kSip), anonymous), ImsError::ImpiMissing);
    EXPECT_TRUE(store_.put_registration(pu(kWork), anonymous)); // only the phone fits
}

TEST_F(HssImsStore, UnregisteredServices) {
    auto r = reg("UNREGISTERED_USER");
    r.erase("impi");
    ASSERT_TRUE(store_.put_registration(pu(kSip), r));
    EXPECT_EQ(state(kSip), ImsState::RegisteredUnregServices);
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION")));
    EXPECT_EQ(state(kSip), ImsState::Registered);
    EXPECT_EQ(error_of(pu(kSip), r), ImsError::ErrorInRegistrationType);
}

TEST_F(HssImsStore, AFailedReauthenticationKeepsTheRegistration) {
    ASSERT_TRUE(store_.begin_authentication(kTablet, kS1, false));
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("AUTHENTICATION_FAILURE", kTablet)));
    EXPECT_EQ(state(kSip), ImsState::NotRegistered);
    EXPECT_TRUE(store_.view(pu(kSip))->scscf_name.empty());
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION")));
    ASSERT_TRUE(store_.begin_authentication(kPhone, kS1, false));
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("AUTHENTICATION_TIMEOUT")));
    EXPECT_EQ(state(kSip), ImsState::Registered);
}

TEST_F(HssImsStore, ResynchronisationOnlyFromTheServingServer) {
    EXPECT_FALSE(store_.begin_authentication(kPhone, kS1, true));
    ASSERT_TRUE(store_.begin_authentication(kPhone, kS1, false));
    EXPECT_TRUE(store_.begin_authentication(kPhone, kS1, true));
    EXPECT_FALSE(store_.begin_authentication(kPhone, kS2, true));
    EXPECT_EQ(store_.begin_authentication("nobody", kS1, false).error().error,
              ImsError::UserNotFound);
}

TEST_F(HssImsStore, RestorationInformationIsKeptPerDevice) {
    EXPECT_EQ(store_.put_restoration(pu(kSip), {{"userName", kPhone}}).error().error,
              ImsError::NotAuthorized);
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION")));
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("INITIAL_REGISTRATION", kTablet)));
    EXPECT_EQ(store_.restoration(pu(kSip)).error().error, ImsError::DataNotFound);
    EXPECT_TRUE(*store_.put_restoration(pu(kSip), {{"userName", kPhone}}));
    EXPECT_FALSE(*store_.put_restoration(pu(kSip), {{"userName", kPhone}}));
    EXPECT_TRUE(*store_.put_restoration(pu(kSip), {{"userName", kTablet}}));
    EXPECT_EQ(store_.put_restoration(pu(kSip), json::object()).error().error,
              ImsError::ImpiMissing);
    EXPECT_EQ(store_.restoration(pu(kTel))->size(), 2U);
    ASSERT_TRUE(store_.put_registration(pu(kSip), reg("USER_DEREGISTRATION", kTablet)));
    EXPECT_EQ(store_.restoration(pu(kSip))->size(), 1U);
    ASSERT_TRUE(store_.delete_restoration(pu(kSip)));
    EXPECT_FALSE(store_.delete_restoration(pu(kSip)));
}

TEST(HssImsConfig, RejectsMalformedSubscriptions) {
    ASSERT_TRUE(hss::parse_ims_subscription(config()));
    auto j = config();
    j["implicitRegistrationSets"][0]["publicIdentities"][0]["impu"] = "alice";
    EXPECT_FALSE(hss::parse_ims_subscription(j));
    j = config();
    j["implicitRegistrationSets"][1]["privateIdentities"] = json::array({"stranger@example.org"});
    EXPECT_FALSE(hss::parse_ims_subscription(j));
    j = config();
    j.erase("privateIdentities");
    EXPECT_FALSE(hss::parse_ims_subscription(j));
    const auto s = hss::parse_ims_subscription(config()).value();
    EXPECT_FALSE(hss::ImsStore::create({s, s}));
}

} // namespace
