// ADR-1106: whom the UDM names for the SMS of a user, how an SMS gets to the SMSF, and which way
// the IP-SM-GW takes. TS 23.540 5.1.3, 5.1.4, 5.1.6, 5.1.9; TS 29.577.

#include <future>
#include <map>
#include <resip/stack/Helper.hxx>
#include <resip/stack/OctetContents.hxx>
#include <string>
#include <vector>

#include "sip_delivery.hpp"
#include "sms_routing/sms_routing.hpp"
#include "sms_way.hpp"
#include "users.hpp"
#include "ways.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::ClientResponse;
using sms_core::Bytes;

constexpr const char* kSmsf = "11111111-0000-4000-8000-000000000001";
constexpr const char* kSmsf2 = "11111111-0000-4000-8000-000000000002";
constexpr const char* kGateway = "22222222-0000-4000-8000-000000000001";
constexpr const char* kGpsi = "msisdn-97150000001";
constexpr const char* kSupi = "imsi-999700000000001";

// The NRF and the other NFs: answers by the start of the URL after the host, and what was asked.
struct Net {
    std::map<std::string, ClientResponse> answers; // "PUT router.test"
    std::map<std::string, json> instances;         // NF type -> profiles
    std::vector<ClientRequest> asked;

    sms_routing::Send send() {
        return [this](const ClientRequest& req) -> tl::expected<ClientResponse, std::string> {
            if (req.url.starts_with("https://nrf.test/")) {
                json found = json::array();
                for (const auto& [type, profiles] : instances) {
                    if (req.url.contains("target-nf-type=" + type + "&")) {
                        for (const auto& one : profiles) {
                            if (!req.url.contains("target-nf-instance-id") ||
                                req.url.ends_with(one.at("nfInstanceId").get<std::string>())) {
                                found.push_back(one);
                            }
                        }
                    }
                }
                return ClientResponse{
                    .status = 200, .headers = {}, .body = json{{"nfInstances", found}}.dump()};
            }
            asked.push_back(req);
            const auto host = req.url.substr(8, req.url.find_first_of(":/", 8) - 8);
            const auto it = answers.find(req.method + " " + host);
            if (it == answers.end()) {
                return tl::unexpected("no connection");
            }
            return it->second;
        };
    }
    void nf(const std::string& type, const char* id, const char* service, const std::string& host) {
        auto& all = instances.try_emplace(type, json::array()).first->second;
        all.push_back({{"nfInstanceId", id},
                       {"nfType", type},
                       {"nfStatus", "REGISTERED"},
                       {"nfServices",
                        json::array({{{"serviceInstanceId", service},
                                      {"serviceName", service},
                                      {"scheme", "https"},
                                      {"fqdn", host}}})}});
    }
};

json smsf_registration(const char* id) {
    return {{"smsfInstanceId", id}, {"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}};
}
json gateway_registration() {
    return {{"ipsmgwIpv4", "10.0.0.9"}, {"nfInstanceId", kGateway}, {"ipSmGwSbiSupInd", true}};
}
udm::SmsRouterUse use(const char* who) {
    return udm::SmsRouterUse(
        {{"router", who},
         {"private_numbers", json::array({{{"first", "97150000000"}, {"last", "97150000009"}}})}});
}

TEST(SmsWay, OnlyThePrivateNumbersGoThroughTheRouter) {
    EXPECT_TRUE(use("LISTED").wants(kGpsi));
    EXPECT_FALSE(use("LISTED").wants("msisdn-97150000010"));
    EXPECT_FALSE(use("LISTED").wants("msisdn-9715000000"));
    EXPECT_FALSE(use("NOBODY").wants(kGpsi));
    EXPECT_TRUE(use("EVERYBODY").wants("msisdn-1"));
    for (const auto& wrong : {json{{"first", "20"}, {"last", "10"}},
                              json{{"first", "1"}, {"last", "20"}},
                              json{{"first", "+1"}, {"last", "+2"}}}) {
        EXPECT_THROW(
            udm::SmsRouterUse({{"router", "LISTED"}, {"private_numbers", json::array({wrong})}}),
            std::exception)
            << wrong;
    }
    EXPECT_THROW(udm::SmsRouterUse({{"router", "ALL"}, {"private_numbers", json::array()}}),
                 std::exception);
}

TEST(SmsWay, TheRouterGetsTheSmsfAndTheAskerOnlyTheRouter) {
    Net net;
    net.nf(
        "SMS_ROUTER", "33333333-0000-4000-8000-000000000001", "nrouter-smservice", "router.test");
    net.answers["PUT router.test"] = {
        .status = 201,
        .headers = {},
        .body =
            R"({"routerNfInstanceId":"33333333-0000-4000-8000-000000000001","routerIpv4":"10.0.0.8"})"};
    sms_routing::Finder finder(net.send(), "https://nrf.test", "UDM", 60s);
    const udm::SmsNodes nodes{.smsf_3gpp = smsf_registration(kSmsf),
                              .smsf_non_3gpp = smsf_registration(kSmsf2),
                              .ip_sm_gw = std::nullopt};
    const auto way = udm::sms_way(use("LISTED"), nodes, kGpsi, kSupi, net.send(), finder);
    ASSERT_TRUE(way);
    EXPECT_EQ(*way,
              json({{"smsRouter",
                     {{"nfInstanceId", "33333333-0000-4000-8000-000000000001"},
                      {"routerIpv4", "10.0.0.8"}}}}));
    ASSERT_EQ(net.asked.size(), 1U);
    EXPECT_TRUE(
        net.asked[0].url.ends_with(std::string("/nrouter-smservice/v1/mt-sm-infos/") + kGpsi))
        << net.asked[0].url;
    const auto given = json::parse(net.asked[0].body);
    EXPECT_EQ(given.at("smsfId"), kSmsf);
    EXPECT_EQ(given.at("supi"), kSupi);
    EXPECT_EQ(given.at("smsfNon3Gpp").at("smsfInstanceId"), kSmsf2);

    // It fails: the asker is told nothing.
    net.answers["PUT router.test"].status = 503;
    EXPECT_EQ(udm::sms_way(use("LISTED"), nodes, kGpsi, kSupi, net.send(), finder).error(),
              udm::SmsWayError::NodeFailed);
    // Another number: as before.
    const auto open = udm::sms_way(use("LISTED"), nodes, "msisdn-1", kSupi, net.send(), finder);
    ASSERT_TRUE(open);
    EXPECT_EQ(open->at("smsf3Gpp").at("smsfInstanceId"), kSmsf);
}

TEST(SmsWay, APhoneInTheImsHasItsGatewayUntilThatIsGone) {
    Net net;
    net.nf("IP_SM_GW", kGateway, "nipsmgw-smservice", "gateway.test");
    net.answers["PUT gateway.test"] = {.status = 200, .headers = {}, .body = "{}"};
    sms_routing::Finder finder(net.send(), "https://nrf.test", "UDM", 0s);
    udm::SmsNodes nodes{.smsf_3gpp = smsf_registration(kSmsf),
                        .smsf_non_3gpp = std::nullopt,
                        .ip_sm_gw = gateway_registration()};
    const auto both = udm::sms_way(use("NOBODY"), nodes, kGpsi, kSupi, net.send(), finder);
    ASSERT_TRUE(both);
    EXPECT_EQ(*both, json({{"ipSmGw", {{"ipSmGwRegistration", gateway_registration()}}}}));
    EXPECT_EQ(net.asked.size(), 1U);

    nodes.smsf_3gpp.reset(); // only in the IMS: the gateway knows the phone itself
    EXPECT_TRUE(udm::sms_way(use("NOBODY"), nodes, kGpsi, kSupi, net.send(), finder));
    EXPECT_EQ(net.asked.size(), 1U);

    net.instances.clear();
    EXPECT_EQ(udm::sms_way(use("NOBODY"), nodes, kGpsi, kSupi, net.send(), finder).error(),
              udm::SmsWayError::Absent);
    nodes.smsf_3gpp = smsf_registration(kSmsf);
    const auto left = udm::sms_way(use("NOBODY"), nodes, kGpsi, kSupi, net.send(), finder);
    ASSERT_TRUE(left);
    EXPECT_TRUE(left->contains("smsf3Gpp"));
    EXPECT_FALSE(left->contains("ipSmGw"));
    EXPECT_EQ(udm::sms_way(use("NOBODY"), {}, kGpsi, kSupi, net.send(), finder).error(),
              udm::SmsWayError::Absent);
}

Bytes phone_says(sms_core::RpMti mti) {
    sms_core::RpMessage rp;
    rp.mti = mti;
    rp.message_reference = 7;
    if (mti == sms_core::RpMti::ErrorMsToNetwork) {
        rp.cause = 22;
    }
    sms_core::CpMessage cp;
    cp.rpdu = sms_core::encode_rp(rp);
    return sms_core::encode_cp(cp);
}

ClientResponse as_client(const sbi_core::http2::Response& resp) {
    return {.status = resp.status, .headers = resp.headers, .body = resp.body};
}

TEST(SmsForward, TheNextSmsfGetsItWhenTheFirstDoesNotHaveThePhone) {
    Net net;
    net.nf("SMSF", kSmsf, "nsmsf-sms", "one.test");
    net.nf("SMSF", kSmsf2, "nsmsf-sms", "two.test");
    net.answers["POST one.test"] = {
        .status = 404, .headers = {}, .body = R"({"cause":"CONTEXT_NOT_FOUND"})"};
    net.answers["POST two.test"] =
        as_client(sms_routing::sms_answer(phone_says(sms_core::RpMti::AckMsToNetwork)));
    sms_routing::Finder finder(net.send(), "https://nrf.test", "SMS_ROUTER", 60s);
    const sms_routing::Route route{.supi = kSupi, .smsfs = {kSmsf, kSmsf2}};
    const auto done = sms_routing::forward_to_smsf(net.send(), finder, route, {1, 2, 3}, 5s);
    EXPECT_TRUE(sms_routing::acknowledged(done));
    EXPECT_EQ(net.asked.size(), 2U);

    // The phone's refusal is a report too, but nobody pays for it.
    net.answers["POST one.test"] =
        as_client(sms_routing::sms_answer(phone_says(sms_core::RpMti::ErrorMsToNetwork)));
    const auto full = sms_routing::forward_to_smsf(net.send(), finder, route, {1}, 5s);
    EXPECT_TRUE(full);
    EXPECT_FALSE(sms_routing::acknowledged(full));
    EXPECT_EQ(net.asked.size(), 3U);

    // Barred: another SMSF cannot help. The answer names neither the SMSF nor the user.
    net.answers["POST one.test"] = {.status = 403,
                                    .headers = {},
                                    .body = R"({"cause":"SERVICE_NOT_ALLOWED","detail":"imsi-1"})"};
    const auto barred =
        sms_routing::answer(sms_routing::forward_to_smsf(net.send(), finder, route, {1}, 5s));
    EXPECT_EQ(net.asked.size(), 4U);
    EXPECT_EQ(barred.status, 403);
    EXPECT_TRUE(barred.body.contains("SERVICE_NOT_ALLOWED"));
    EXPECT_FALSE(barred.body.contains("imsi")) << barred.body;
    EXPECT_EQ(sms_routing::forward_to_smsf(net.send(), finder, {}, {1}, 5s).error().cause,
              "ROUTING_INFO_NOT_FOUND");
}

TEST(SmsRoutes, TheyEndAndAreCounted) {
    sms_routing::Routes routes(1, 300s);
    const auto now = sms_routing::Clock::now();
    using Put = sms_routing::Routes::Put;
    EXPECT_EQ(routes.put(kGpsi, {kSupi, {kSmsf}}, now), Put::Created);
    EXPECT_EQ(routes.put(kGpsi, {kSupi, {kSmsf2}}, now), Put::Updated);
    EXPECT_EQ(routes.put("msisdn-2", {}, now), Put::Full);
    EXPECT_EQ(routes.get(kGpsi, now)->smsfs.front(), kSmsf2);
    EXPECT_FALSE(routes.get(kGpsi, now + 300s));
    EXPECT_EQ(routes.put(kGpsi, {}, now + 301s), Put::Created);
    routes.sweep(now + 700s);
    EXPECT_EQ(routes.size(), 0U);
}

TEST(SmsWays, NoSecondWayWhenThePhoneMayHaveTheSms) {
    using ipsmgw::Order;
    using ipsmgw::SipFailure;
    int smsf = 0;
    std::optional<SipFailure> ims_fails;
    sms_routing::Outcome from_smsf = phone_says(sms_core::RpMti::AckMsToNetwork);
    const ipsmgw::Ways ways{.ims = [&]() -> tl::expected<sms_core::RpMessage, SipFailure> {
                                if (ims_fails) {
                                    return tl::unexpected(*ims_fails);
                                }
                                sms_core::RpMessage ack;
                                ack.mti = sms_core::RpMti::AckMsToNetwork;
                                return ack;
                            },
                            .smsf =
                                [&] {
                                    ++smsf;
                                    return from_smsf;
                                }};
    const sms_core::CpMessage cp;
    EXPECT_TRUE(sms_routing::acknowledged(ipsmgw::deliver(Order::ImsFirst, ways, cp)));
    EXPECT_EQ(smsf, 0);
    ims_fails = SipFailure::NotSent;
    EXPECT_TRUE(sms_routing::acknowledged(ipsmgw::deliver(Order::ImsFirst, ways, cp)));
    EXPECT_EQ(smsf, 1);
    EXPECT_EQ(ipsmgw::deliver(Order::ImsOnly, ways, cp).error().status, 504);
    ims_fails = SipFailure::NoReport;
    EXPECT_EQ(ipsmgw::deliver(Order::ImsFirst, ways, cp).error().status, 504);
    EXPECT_EQ(smsf, 1) << "the phone would have it twice";

    ims_fails.reset();
    from_smsf = tl::unexpected(sms_routing::NotDelivered{404, "CONTEXT_NOT_FOUND"});
    EXPECT_TRUE(sms_routing::acknowledged(ipsmgw::deliver(Order::SmsfFirst, ways, cp)));
    from_smsf = tl::unexpected(sms_routing::NotDelivered{504, ""});
    EXPECT_FALSE(ipsmgw::deliver(Order::SmsfFirst, ways, cp));
    EXPECT_EQ(ipsmgw::deliver(Order::ImsFirst, {}, cp).error().cause, "ROUTING_INFO_NOT_FOUND");
}

TEST(SmsInTheIms, OnlyThePhoneThatGotTheSmsCanReportIt) {
    std::vector<std::unique_ptr<resip::SipMessage>> out;
    std::mutex mutex;
    ipsmgw::SipDelivery sip({.own_uri = "sip:gateway.test", .report_time = 300ms, .most = 1},
                            [&](std::unique_ptr<resip::SipMessage> m) {
                                const std::scoped_lock lock(mutex);
                                out.push_back(std::move(m));
                            });
    const auto last = [&](std::size_t n) -> resip::SipMessage* {
        for (int i = 0; i < 200; ++i) {
            {
                const std::scoped_lock lock(mutex);
                if (out.size() >= n) {
                    return out[n - 1].get();
                }
            }
            std::this_thread::sleep_for(1ms);
        }
        return nullptr;
    };
    const ipsmgw::User user{.supi = kSupi,
                            .impu = "sip:bob@ims.test",
                            .impus = {"sip:bob@ims.test", "tel:+97150000001"},
                            .scscf = resip::Uri("sip:scscf.test")};
    sms_core::RpMessage sms;
    sms.mti = sms_core::RpMti::DataNetworkToMs;
    sms.message_reference = 7;
    sms.user_data = Bytes{4, 0};
    auto sent = std::async(std::launch::async, [&] { return sip.deliver(user, sms); });
    auto* message = last(1);
    ASSERT_NE(message, nullptr);
    EXPECT_EQ(message->header(resip::h_RequestLine).uri().toString(), "sip:bob@ims.test");
    EXPECT_EQ(message->header(resip::h_RequestDispositions).front().value(), "no-fork");
    EXPECT_EQ(sip.deliver(user, sms).error(), ipsmgw::SipFailure::Busy);

    const auto report = [&](const char* who, bool in_reply) {
        sms_core::RpMessage ack;
        ack.mti = sms_core::RpMti::AckMsToNetwork;
        ack.message_reference = 7;
        const auto octets = sms_core::encode_rp(ack);
        const std::unique_ptr<resip::SipMessage> m(
            resip::Helper::makeRequest(resip::NameAddr("<sip:gateway.test>"),
                                       resip::NameAddr(resip::Data(who)),
                                       resip::MESSAGE));
        m->header(resip::h_PAssertedIdentities).push_back(resip::NameAddr(resip::Data(who)));
        if (in_reply) {
            m->header(resip::h_InReplyTo) = message->header(resip::h_CallId);
        }
        const resip::OctetContents body(
            resip::Data(reinterpret_cast<const char*>(octets.data()),
                        static_cast<resip::Data::size_type>(octets.size())),
            resip::Mime("application", "vnd.3gpp.sms"));
        m->setContents(&body);
        m->header(resip::h_Vias).front().transport() = "UDP";
        m->header(resip::h_Vias).front().sentHost() = "127.0.0.1";
        const auto text = resip::Data::from(*m); // as it comes from the network
        const std::unique_ptr<resip::SipMessage> wire(resip::SipMessage::make(text));
        sip.request(*wire);
    };
    report("<sip:eve@ims.test>", true);
    EXPECT_EQ(last(2)->header(resip::h_StatusLine).responseCode(), 488);
    report("<tel:+97150000001>", false);
    EXPECT_EQ(last(3)->header(resip::h_StatusLine).responseCode(), 202);
    const auto got = sent.get();
    ASSERT_TRUE(got);
    EXPECT_EQ(got->mti, sms_core::RpMti::AckMsToNetwork);

    EXPECT_EQ(sip.deliver(user, sms).error(), ipsmgw::SipFailure::NoReport);
}

TEST(SmsUsers, TheHssNamesTheNumberAndTheUdmHearsOfTheGateway) {
    std::vector<std::string> told;
    ipsmgw::Users users(
        {.hss_base = "https://hss.test",
         .udm_base = "https://udm.test",
         .instance_id = kGateway,
         .ipv4 = "10.0.0.9",
         .most = 1},
        [&](const ClientRequest& req) -> tl::expected<ClientResponse, std::string> {
            if (req.url.ends_with("/private-identities")) {
                return ClientResponse{
                    .status = 200,
                    .headers = {},
                    .body =
                        req.url.contains("bob")
                            ? R"({"privateIdentities":[{"privateIdentity":"bob@ims.test","privateIdentityType":"IMPI"},{"privateIdentity":"999700000000001","privateIdentityType":"IMSI"}]})"
                            : R"({"privateIdentities":[{"privateIdentity":"999700000000002","privateIdentityType":"IMSI"}]})"};
            }
            if (req.url.ends_with("/ims-associated-identities")) {
                return ClientResponse{
                    .status = 200,
                    .headers = {},
                    .body =
                        R"({"irsState":"REGISTERED","publicIdentities":{"publicIdentities":[{"imsPublicId":"sip:bob@ims.test","identityType":"DISTINCT_IMPU"},{"imsPublicId":"tel:+97150000001","identityType":"DISTINCT_IMPU"}]}})"};
            }
            told.push_back(req.method + " " + req.url);
            return ClientResponse{.status = 204, .headers = {}, .body = ""};
        });
    EXPECT_TRUE(users.registered("sip:bob@ims.test", resip::Uri("sip:scscf.test")));
    EXPECT_EQ(users.find(kGpsi, "")->supi, kSupi);
    EXPECT_EQ(users.find("", kSupi)->impu, "sip:bob@ims.test");
    EXPECT_FALSE(users.registered("sip:carol@ims.test", resip::Uri("sip:scscf.test"))) << "full";
    EXPECT_TRUE(users.left("tel:+97150000001"));
    EXPECT_FALSE(users.find(kGpsi, kSupi));
    const auto at =
        std::string("https://udm.test/nudm-uecm/v1/") + kSupi + "/registrations/ip-sm-gw";
    EXPECT_EQ(told, (std::vector<std::string>{"PUT " + at, "DELETE " + at}));
}

} // namespace
