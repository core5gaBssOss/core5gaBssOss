// The HSS's IMS registration state (ADR-0819), per TS 29.562 V19.6.0 clause 5.2.2. No processes.
#include "ims_store.hpp"

#include <gtest/gtest.h>

namespace {
using hss::ImsError;
using hss::ImsState;
using nlohmann::json;

constexpr const char* kImpi = "999700000000101@ims.mnc070.mcc999.3gppnetwork.org";
constexpr const char* kSip = "sip:alice@ims.mnc070.mcc999.3gppnetwork.org";
constexpr const char* kTel = "tel:+999700000101";
constexpr const char* kHome = "ims.mnc070.mcc999.3gppnetwork.org";
constexpr const char* kS1 = "sip:scscf1.ims.mnc070.mcc999.3gppnetwork.org";
constexpr const char* kS2 = "sip:scscf2.ims.mnc070.mcc999.3gppnetwork.org";

json config() {
    return {
        {"impi", kImpi},
        {"imsi", "999700000000101"},
        {"publicIdentities", json::array({{{"impu", kSip}}, {{"impu", kTel}, {"barred", true}}})},
        {"allowedVisitedNetworks", json::array({kHome})},
        {"scscfSelectionAssistanceInfo", {{"scscfNames", json::array({kS1})}}},
        {"profile", json::object()}};
}

json reg(const char* type, const char* server = kS1) {
    return {{"impi", kImpi},
            {"imsRegistrationType", type},
            {"cscfServerName", server},
            {"deregCallbackUri", std::string("https://") + (server == kS1 ? "s1" : "s2") + "/d"}};
}

class HssImsStore : public ::testing::Test {
protected:
    hss::ImsStore store_{{hss::parse_ims_subscription(config()).value()}};
    const std::string impu_ = std::string("impu-") + kSip;
    const std::string tel_ = std::string("impu-") + kTel;
    const std::string impi_ = std::string("impi-") + kImpi;
};

TEST_F(HssImsStore, AuthorizeGivesSelectionInfoFirstAndTheAssignedServerAfterwards) {
    auto a = store_.authorize(kSip, kImpi, "REGISTRATION", kHome, false);
    ASSERT_TRUE(a);
    EXPECT_FALSE(a->subsequent);
    EXPECT_EQ(a->scscf_selection.at("scscfNames").at(0), kS1);
    ASSERT_TRUE(store_.put_registration(impu_, reg("INITIAL_REGISTRATION")));
    a = store_.authorize(kSip, kImpi, "REGISTRATION", kHome, false);
    ASSERT_TRUE(a);
    EXPECT_TRUE(a->subsequent);
    EXPECT_EQ(a->scscf_name, kS1);
}

TEST_F(HssImsStore, AuthorizeRefusals) {
    const auto error = [&](const char* impu, const char* impi, const char* type, const char* vn) {
        const auto a = store_.authorize(impu, impi, type, vn, false);
        EXPECT_FALSE(a);
        return a ? ImsError::DataNotFound : a.error().error;
    };
    EXPECT_EQ(error("sip:bob@example.org", kImpi, "REGISTRATION", kHome), ImsError::UserNotFound);
    EXPECT_EQ(error(kSip, "other@example.org", "REGISTRATION", kHome),
              ImsError::IdentitiesDoNotMatch);
    EXPECT_EQ(error(kSip, kImpi, "REGISTRATION", "visited.example.org"), ImsError::NotAuthorized);
    EXPECT_EQ(error(kTel, kImpi, "REGISTRATION", kHome), ImsError::NotAuthorized); // barred
    EXPECT_EQ(error(kSip, kImpi, "DEREGISTRATION", kHome), ImsError::NotAuthorized);
    // An emergency registration is not refused for roaming or barring.
    EXPECT_TRUE(store_.authorize(kTel, kImpi, "REGISTRATION", "visited.example.org", true));
}

TEST_F(HssImsStore, RegistrationLifecycleCoversTheWholeImplicitRegistrationSet) {
    EXPECT_EQ(*store_.begin_authentication(kImpi, kS1), "999700000000101");
    EXPECT_EQ(*store_.state(impu_), ImsState::AuthenticationPending);
    const auto first = store_.put_registration(impu_, reg("INITIAL_REGISTRATION"));
    ASSERT_TRUE(first);
    EXPECT_TRUE(first->created);
    EXPECT_EQ(*store_.state(tel_), ImsState::Registered);
    EXPECT_EQ(*store_.scscf_name(tel_), kS1);
    const auto again = store_.put_registration(impu_, reg("RE_REGISTRATION"));
    ASSERT_TRUE(again);
    EXPECT_FALSE(again->created);
    // 5.2.2.4.2: the private identity deregisters every public one.
    ASSERT_TRUE(store_.put_registration(impi_, reg("USER_DEREGISTRATION")));
    EXPECT_EQ(*store_.state(impu_), ImsState::NotRegistered);
    EXPECT_FALSE(store_.scscf_name(impu_));
}

TEST_F(HssImsStore, AnotherServerNeedsTheReselectionIndicator) {
    ASSERT_TRUE(store_.put_registration(impu_, reg("INITIAL_REGISTRATION")));
    const auto refused = store_.put_registration(impu_, reg("INITIAL_REGISTRATION", kS2));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().error, ImsError::IdentityAlreadyRegistered);
    EXPECT_EQ(refused.error().current_scscf, kS1);
    EXPECT_FALSE(store_.put_registration(impu_, reg("USER_DEREGISTRATION", kS2)));

    auto reselect = reg("INITIAL_REGISTRATION", kS2);
    reselect["scscfReselectionIndicator"] = true;
    const auto moved = store_.put_registration(impu_, reselect);
    ASSERT_TRUE(moved);
    ASSERT_TRUE(moved->notice);
    EXPECT_EQ(moved->notice->callback_uri, "https://s1/d");
    EXPECT_EQ(moved->notice->reason_code, "NEW_SERVER_ASSIGNED");
    EXPECT_EQ(*store_.scscf_name(impu_), kS2);
}

TEST_F(HssImsStore, RegistrationTypeErrors) {
    const auto early = store_.put_registration(impu_, reg("RE_REGISTRATION"));
    ASSERT_FALSE(early);
    EXPECT_EQ(early.error().error, ImsError::ErrorInRegistrationType);
    const auto by_impi = store_.put_registration(impi_, reg("INITIAL_REGISTRATION"));
    ASSERT_FALSE(by_impi);
    EXPECT_EQ(by_impi.error().error, ImsError::ErrorInRegistrationType);
}

TEST_F(HssImsStore, AFailedReauthenticationKeepsTheRegistration) {
    ASSERT_TRUE(store_.begin_authentication(kImpi, kS1));
    ASSERT_TRUE(store_.put_registration(impu_, reg("AUTHENTICATION_FAILURE")));
    EXPECT_EQ(*store_.state(impu_), ImsState::NotRegistered);
    ASSERT_TRUE(store_.put_registration(impu_, reg("INITIAL_REGISTRATION")));
    ASSERT_TRUE(store_.begin_authentication(kImpi, kS1));
    ASSERT_TRUE(store_.put_registration(impu_, reg("AUTHENTICATION_TIMEOUT")));
    EXPECT_EQ(*store_.state(impu_), ImsState::Registered);
}

TEST_F(HssImsStore, HssInitiatedDeregistrationNamesTheCallback) {
    EXPECT_FALSE(store_.deregister(kImpi, "PERMANENT_TERMINATION", "x"));
    ASSERT_TRUE(store_.put_registration(impu_, reg("INITIAL_REGISTRATION")));
    const auto n = store_.deregister(kImpi, "PERMANENT_TERMINATION", "subscription ended");
    ASSERT_TRUE(n);
    EXPECT_EQ(n->callback_uri, "https://s1/d");
    EXPECT_EQ(*store_.state(impu_), ImsState::NotRegistered);
}

TEST_F(HssImsStore, RestorationInformationLifecycle) {
    EXPECT_EQ(store_.put_restoration(impu_, json::object()).error().error, ImsError::NotAuthorized);
    ASSERT_TRUE(store_.put_registration(impu_, reg("INITIAL_REGISTRATION")));
    EXPECT_EQ(store_.restoration(impu_).error().error, ImsError::DataNotFound);
    EXPECT_TRUE(*store_.put_restoration(impu_, {{"userName", kImpi}}));
    EXPECT_FALSE(*store_.put_restoration(impu_, {{"userName", kImpi}}));
    EXPECT_EQ(store_.restoration(tel_)->at("userName"), kImpi);
    ASSERT_TRUE(store_.delete_restoration(impu_));
    EXPECT_FALSE(store_.delete_restoration(impu_));
}

TEST(HssImsConfig, RejectsMalformedSubscriptions) {
    auto j = config();
    j["publicIdentities"][0]["impu"] = "alice";
    EXPECT_FALSE(hss::parse_ims_subscription(j));
    j = config();
    j.erase("impi");
    EXPECT_FALSE(hss::parse_ims_subscription(j));
    j = config();
    j["publicIdentities"] = json::array();
    EXPECT_FALSE(hss::parse_ims_subscription(j));
}

} // namespace
