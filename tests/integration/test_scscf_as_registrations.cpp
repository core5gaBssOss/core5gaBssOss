// ADR-0920: the third-party REGISTER of the S-CSCF, TS 24.229 5.4.1.7. No processes.

#include <resip/stack/Helper.hxx>

#include "as_registrations.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

constexpr const char* kAlice = "sip:alice@ims.test";

sbi_gen::Ifc on_register(const std::string& as,
                         std::optional<bool> goes_on,
                         const std::vector<std::string>& types = {}) {
    nlohmann::json spt{{"conditionNegated", false}, {"sptGroup", {0}}, {"sipMethod", "REGISTER"}};
    if (!types.empty()) {
        spt["regType"] = types;
    }
    nlohmann::json ifc{
        {"priority", 1},
        {"trigger", {{"conditionType", "CNF"}, {"sptList", nlohmann::json::array({spt})}}},
        {"appServer", {{"asUri", as}}}};
    if (goes_on) {
        ifc["appServer"]["sessionContinue"] = *goes_on;
    }
    return ifc.get<sbi_gen::Ifc>();
}

class AsRegistrations : public ::testing::Test {
protected:
    std::vector<std::unique_ptr<resip::SipMessage>> sent;
    std::vector<std::string> deregistered;
    scscf::AsRegistrations as{
        {.server_name = "sip:scscf.test",
         .route_uri = "sip:192.0.2.60:6060",
         .home_network = "ims.test",
         .shared_ifc_sets = {}},
        [this](std::unique_ptr<resip::SipMessage> m) { sent.push_back(std::move(m)); },
        [this](const std::string& impi) { deregistered.push_back(impi); }};

    static scscf::Binding binding(std::vector<sbi_gen::Ifc> ifcs) {
        scscf::Binding b;
        b.impi = "alice@ims.test";
        b.profile.identities = {{.uri = "sip:hidden@ims.test", .display_name = "", .barred = true},
                                {.uri = kAlice, .display_name = "", .barred = false}};
        scscf::ServiceProfile service;
        service.identities = {"sip:hidden@ims.test", kAlice};
        service.ifcs = std::move(ifcs);
        b.profile.services = {service};
        b.icid = "icid-1";
        b.expires_at = std::chrono::steady_clock::now() + 600s;
        return b;
    }
    void registers(const scscf::Binding& b) {
        as.changed({.impi = b.impi, .ended = {}, .bound = b, .request = nullptr});
    }
    void leaves(const scscf::Binding& b) {
        as.changed({.impi = b.impi,
                    .ended = {{b, scscf::End::kExpired}},
                    .bound = std::nullopt,
                    .request = nullptr});
    }
    void answer(int code) {
        const std::unique_ptr<resip::SipMessage> r(resip::Helper::makeResponse(*sent.back(), code));
        EXPECT_TRUE(as.response(*r));
        EXPECT_FALSE(as.response(*r)) << "answered once";
    }
};

TEST_F(AsRegistrations, TellsTheServerWhoCameAndWhoLeft) {
    const auto b = binding({on_register("sip:as.test", true)});
    registers(b);
    ASSERT_EQ(sent.size(), 1U);
    const auto& m = *sent[0];
    EXPECT_EQ(m.method(), resip::REGISTER);
    EXPECT_EQ(m.header(resip::h_RequestLine).uri().host(), "as.test");
    EXPECT_EQ(m.header(resip::h_To).uri().toString(), kAlice) << "the first one not barred";
    EXPECT_EQ(m.header(resip::h_From).uri().host(), "scscf.test");
    EXPECT_EQ(m.header(resip::h_Contacts).front().uri().toString(), "sip:192.0.2.60:6060")
        << "where an application server sends its own requests to";
    EXPECT_GT(m.header(resip::h_Expires).value(), 590U);
    leaves(b);
    ASSERT_EQ(sent.size(), 2U);
    EXPECT_EQ(sent[1]->header(resip::h_Expires).value(), 0U);
}

TEST_F(AsRegistrations, TheKindOfRegistrationIsACondition) {
    auto b = binding({on_register("sip:as.test", true, {"INITIAL_REGISTRATION"})});
    registers(b);
    EXPECT_EQ(sent.size(), 1U);
    b.refreshed = true;
    registers(b);
    leaves(b);
    EXPECT_EQ(sent.size(), 1U) << "neither a re-registration nor a deregistration";
}

TEST_F(AsRegistrations, AFailedServerEndsTheRegistrationOnlyWhenItsProfileSaysSo) {
    registers(binding({on_register("sip:as.test", true)}));
    answer(408);
    registers(binding({on_register("sip:as.test", std::nullopt)}));
    answer(503);
    registers(binding({on_register("sip:as.test", false)}));
    answer(403); // it does not want this user: no failure of the server
    EXPECT_TRUE(deregistered.empty());
    registers(binding({on_register("sip:as.test", false)}));
    answer(500);
    EXPECT_EQ(deregistered, std::vector<std::string>{"alice@ims.test"});
    leaves(binding({on_register("sip:as.test", false)}));
    answer(500);
    EXPECT_EQ(deregistered.size(), 1U) << "it left already";
}

} // namespace
