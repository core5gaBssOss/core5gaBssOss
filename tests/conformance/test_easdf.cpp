// ADR-0913: the EASDF: DNS messages (RFC 1035, RFC 6891, RFC 7871) and what is done with them
// (TS 29.556 5.2.3).

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <optional>
#include <string>
#include <thread>

#include "dns.hpp"
#include "dns_server.hpp"
#include "resolver.hpp"

#include <gtest/gtest.h>

namespace {

using namespace easdf;

void name(Bytes& out, const std::string& text) {
    std::size_t from = 0;
    while (from < text.size()) {
        const auto dot = std::min(text.find('.', from), text.size());
        out.push_back(static_cast<std::uint8_t>(dot - from));
        out.insert(out.end(),
                   text.begin() + static_cast<std::ptrdiff_t>(from),
                   text.begin() + static_cast<std::ptrdiff_t>(dot));
        from = dot + 1;
    }
    out.push_back(0);
}

Bytes query(const std::string& of, std::uint8_t type = 1) {
    Bytes out{0x12, 0x34, 0x01, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    name(out, of);
    out.insert(out.end(), {0, type, 0, 1});
    return out;
}

const ClientSubnet kSubnet{.family = 1, .source_prefix = 24, .address = {198, 51, 100, 0}};

TEST(EasdfDns, ReadsTheQuestion) {
    const auto got = parse(query("Video.Example.COM", 28));
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(got->id, 0x1234);
    EXPECT_FALSE(got->response);
    EXPECT_EQ(got->name, "video.example.com");
    EXPECT_EQ(got->type, kTypeAaaa);
    EXPECT_FALSE(got->subnet.has_value());
}

TEST(EasdfDns, PutsTheClientSubnetInAsTheRfcHasIt) {
    const auto plain = query("a.example");
    const auto with = with_subnet(plain, kSubnet);
    // RFC 6891 6.1.2 and RFC 7871 6, octet by octet.
    const Bytes record{0, 0, 41, 0x04, 0xD0, 0, 0,  0, 0,   0,  11,
                       0, 8, 0,  7,    0,    1, 24, 0, 198, 51, 100};
    EXPECT_EQ(Bytes(with.begin() + static_cast<std::ptrdiff_t>(plain.size()), with.end()), record);
    EXPECT_EQ(with[11], 1);
    EXPECT_EQ(parse(with)->subnet, kSubnet);

    const ClientSubnet other{.family = 1, .source_prefix = 20, .address = {10, 1, 0xFF, 0}};
    const auto replaced = parse(with_subnet(with, other));
    ASSERT_TRUE(replaced.has_value());
    EXPECT_EQ(replaced->subnet->address, (Bytes{10, 1, 0xF0, 0})) << "bits behind the prefix are 0";

    const auto without = with_subnet(with, std::nullopt);
    ASSERT_TRUE(parse(without).has_value());
    EXPECT_FALSE(parse(without)->subnet.has_value());
    EXPECT_EQ(without.size(), plain.size() + 11) << "the OPT record itself stays";
    EXPECT_EQ(with_subnet(plain, std::nullopt), plain);
}

TEST(EasdfDns, KeepsTheOtherOptionsAndDropsWhatFollows) {
    auto packet = query("a.example");
    packet[11] = 2;
    const Bytes opt{0, 0, 41, 0x10, 0, 0, 0, 0x80, 0, 0,  18, 0, 10, 0, 3,
                    7, 7, 7,  0,    8, 0, 7, 0,    1, 24, 0,  1, 2,  3};
    packet.insert(packet.end(), opt.begin(), opt.end());
    const Bytes last{0, 0, 16, 0, 1, 0, 0, 0, 0, 0, 1, 0};
    packet.insert(packet.end(), last.begin(), last.end());
    ASSERT_TRUE(parse(packet).has_value());
    const auto out = with_subnet(packet, kSubnet);
    EXPECT_EQ(parse(out)->subnet, kSubnet);
    EXPECT_EQ(out[11], 1);
    const Bytes cookie{0, 10, 0, 3, 7, 7, 7};
    EXPECT_NE(std::search(out.begin(), out.end(), cookie.begin(), cookie.end()), out.end());
    EXPECT_NE(std::search(out.begin(), out.end(), opt.begin(), opt.begin() + 9), out.end())
        << "size and DO bit as they were";
}

TEST(EasdfDns, AnswersAQuestionItself) {
    const auto asked = query("a.example");
    const auto out = answer(asked, {{192, 0, 2, 7}, Bytes(16, 1), {192, 0, 2, 8}}, 60);
    const auto got = parse(out);
    ASSERT_TRUE(got.has_value());
    EXPECT_TRUE(got->response);
    EXPECT_EQ(got->id, 0x1234);
    EXPECT_EQ(got->addresses, (std::vector<Bytes>{{192, 0, 2, 7}, {192, 0, 2, 8}}));
    EXPECT_EQ(got->answer_names, std::vector<std::string>{"a.example"});
    EXPECT_TRUE(parse(answer(query("a.example", 15), {{192, 0, 2, 7}}, 60))->addresses.empty());
    EXPECT_EQ(failure(asked, kServFail)[3] & 0x0F, 2);
}

TEST(EasdfDns, SendsALongAnswerOverTcp) {
    const auto asked = query("a.example");
    const auto lengthy = answer(asked, std::vector<Bytes>(40, Bytes{192, 0, 2, 7}), 60);
    ASSERT_GT(lengthy.size(), 512U);
    const auto cut = for_udp(asked, lengthy);
    EXPECT_LE(cut.size(), 512U);
    EXPECT_NE(cut[2] & 0x02, 0) << "TC";
    EXPECT_TRUE(parse(cut).has_value());
    EXPECT_EQ(for_udp(with_subnet(asked, kSubnet), lengthy), lengthy) << "asked with 1232 octets";
}

TEST(EasdfDns, RefusesWhatIsBroken) {
    const auto good = with_subnet(query("video.example.com"), kSubnet);
    for (std::size_t i = 0; i < good.size(); ++i) {
        const Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(i));
        EXPECT_FALSE(parse(cut).has_value()) << i;
        EXPECT_NO_THROW((void)with_subnet(cut, std::nullopt));
        EXPECT_NO_THROW((void)for_udp(cut, cut));
    }
    Bytes loop{0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xC0, 12, 0, 1, 0, 1};
    EXPECT_FALSE(parse(loop).has_value()) << "a name that points at itself";
    auto dotted = query("ab.example");
    dotted[13] = '.';
    EXPECT_FALSE(parse(dotted).has_value()) << "a dot inside a label";
    auto two = query("a.example");
    two[5] = 2;
    EXPECT_FALSE(parse(two).has_value());
}

using nlohmann::json;
using namespace std::chrono_literals;

const Bytes kPhone{10, 45, 0, 7};

// The world of a resolver: what it asks and reports, and what the phone gets.
struct World {
    struct Asked {
        std::vector<Bytes> servers;
        Bytes query;
        Resolver::Answered answered;
    };
    std::vector<Asked> asked;
    std::vector<json> reports;
    std::vector<Bytes> got;
    Resolver resolver;

    explicit World(Resolver::Limits limits = {})
        : resolver({.ask =
                        [this](const std::vector<Bytes>& servers,
                               const Bytes& packet,
                               Resolver::Answered answered) {
                            asked.push_back({servers, packet, std::move(answered)});
                        },
                    .report =
                        [this](const std::string&,
                               const std::string& uri,
                               const sbi_gen::DnsContextNotification& report) {
                            EXPECT_EQ(uri, "https://smf/n");
                            for (const auto& one : json(report).at("eventreportList")) {
                                reports.push_back(one);
                            }
                        }},
                   limits) {}
    void ask(const std::string& name, const Bytes& from = kPhone) {
        resolver.query(from, query(name), [this](const Bytes& out) { got.push_back(out); });
    }
    void answer_last(const std::vector<Bytes>& addresses, const Bytes& server = {9, 9, 9, 9}) {
        const auto last = asked.back();
        last.answered(answer(last.query, addresses, 60), server);
    }
    std::vector<Bytes> last_addresses() const { return parse(got.back())->addresses; }
};

json ends_with(const std::string& text) {
    return json{
        {"stringMatchingRule",
         {{"stringMatchingConditions",
           json::array({json{{"matchingString", text}, {"matchingOperator", "ENDS_WITH"}}})}}}};
}
json on_query(const std::string& id, int precedence, const std::string& end, const json& actions) {
    return json{{"dnsRuleId", id},
                {"precedence", precedence},
                {"dnsQueryMdtList",
                 {{"q", {{"mdtId", "q"}, {"fqdnPatternList", json::array({ends_with(end)})}}}}},
                {"actionList", actions}};
}
json context(const json& rules) {
    return json{{"ueIpv4Addr", "10.45.0.7"},
                {"dnn", "internet"},
                {"sNssai", {{"sst", 1}}},
                {"notifyUri", "https://smf/n"},
                {"dnsRules", rules}};
}
const json kForward{{"a", {{"applyAction", "FORWARD"}}}};

TEST(EasdfRules, OptionAAndOptionB) {
    World world;
    const json subnet{
        {"a",
         {{"applyAction", "FORWARD"},
          {"fwdParas",
           {{"ecsOptionInfo",
             {{"ecsOption",
               {{"sourcePrefixLength", 24}, {"ipAddr", {{"ipv4Addr", "198.51.100.9"}}}}}}}}}}}};
    const json local{
        {"a",
         {{"applyAction", "FORWARD"},
          {"fwdParas",
           {{"dnsServerAddressInfo",
             {{"dnsServerAddressList", json::array({json{{"ipv4Addr", "192.0.2.53"}}})}}}}}}}};
    ASSERT_TRUE(world.resolver
                    .create(context({{"1", on_query("1", 20, ".example.com", subnet)},
                                     {"2", on_query("2", 10, "video.example.com", local)}}))
                    .has_value());
    world.ask("www.example.com");
    ASSERT_EQ(world.asked.size(), 1U);
    EXPECT_TRUE(world.asked[0].servers.empty()) << "the servers of the settings";
    EXPECT_EQ(parse(world.asked[0].query)->subnet, kSubnet);
    world.answer_last({{192, 0, 2, 7}});
    ASSERT_EQ(world.got.size(), 1U);
    EXPECT_EQ(world.last_addresses(), (std::vector<Bytes>{{192, 0, 2, 7}}));
    EXPECT_FALSE(parse(world.got[0])->edns) << "the phone did not ask with EDNS";

    world.ask("VIDEO.example.com");
    EXPECT_EQ(world.asked[1].servers, (std::vector<Bytes>{{192, 0, 2, 53}}))
        << "the lower value goes first";
    EXPECT_FALSE(parse(world.asked[1].query)->subnet.has_value());

    // No rule, and no context: the servers of the settings.
    world.ask("www.example.org");
    world.ask("www.example.com", {10, 45, 0, 8});
    ASSERT_EQ(world.asked.size(), 4U);
    EXPECT_EQ(world.asked[2].query, query("www.example.org"));
    EXPECT_EQ(world.asked[3].query, query("www.example.com"));
}

TEST(EasdfRules, ThePhonesOwnSubnetDoesNotLeaveAndComesBack) {
    World world;
    const ClientSubnet own{.family = 1, .source_prefix = 32, .address = {10, 45, 0, 7}};
    world.resolver.query(kPhone, with_subnet(query("a.example"), own), [&](const Bytes& out) {
        world.got.push_back(out);
    });
    EXPECT_FALSE(parse(world.asked.at(0).query)->subnet.has_value());
    world.asked[0].answered(with_subnet(answer(world.asked[0].query, {{1, 2, 3, 4}}, 60), kSubnet),
                            {9, 9, 9, 9});
    EXPECT_EQ(parse(world.got.at(0))->subnet, own);
}

json responses(const json& actions) {
    return json{{"dnsRuleId", "7"},
                {"precedence", 5},
                {"dnsRspMdtList",
                 {{"r",
                   {{"mdtId", "r"},
                    {"easIpv4AddrRanges",
                     json::array({json{{"start", "192.0.2.0"}, {"end", "192.0.2.15"}}})}}}}},
                {"actionList", actions}};
}

TEST(EasdfRules, TheSmfHearsOfTheServerBeforeThePhoneDoes) {
    World world;
    const json hold{{"b", {{"applyAction", "BUFFER"}}}, {"r", {{"applyAction", "REPORT"}}}};
    const auto data = context({{"r", responses(hold)}});
    const auto id = world.resolver.create(data);
    ASSERT_TRUE(id.has_value());
    world.ask("a.example");
    world.answer_last({{203, 0, 113, 1}});
    EXPECT_EQ(world.got.size(), 1U) << "another address: nothing to wait for";
    EXPECT_TRUE(world.reports.empty());

    world.ask("a.example");
    world.answer_last({{192, 0, 2, 9}});
    EXPECT_EQ(world.got.size(), 1U) << "the phone waits";
    ASSERT_EQ(world.reports.size(), 1U);
    EXPECT_EQ(world.reports[0]["dnsRspReport"],
              (json{{"fqdn", "a.example"}, {"easIpv4Addresses", json::array({"192.0.2.9"})}}));
    EXPECT_EQ(world.reports[0]["dnsRuleId"], 7);
    const auto message = world.reports[0].at("dnsMsgId").get<std::string>();

    auto once = data;
    once["dnsRules"]["go"] = json{{"dnsMsgId", message}, {"actionList", kForward}};
    ASSERT_FALSE(world.resolver.replace(*id, once).has_value());
    ASSERT_EQ(world.got.size(), 2U);
    EXPECT_EQ(world.last_addresses(), (std::vector<Bytes>{{192, 0, 2, 9}}));
    EXPECT_EQ(world.resolver.get(*id), data) << "a One-Time DNS rule is not kept";
    EXPECT_TRUE(world.resolver.replace(*id, once).has_value()) << "the message is gone";

    // New actions of the rule are for what waits, too.
    world.ask("a.example");
    world.answer_last({{192, 0, 2, 9}});
    EXPECT_EQ(world.got.size(), 2U);
    ASSERT_FALSE(world.resolver.replace(*id, context({{"r", responses(kForward)}})).has_value());
    EXPECT_EQ(world.got.size(), 3U);
}

TEST(EasdfRules, ASilentSmfDoesNotLeaveThePhoneWithoutAnAnswer) {
    World world({.buffer_time = 500ms});
    ASSERT_TRUE(
        world.resolver.create(context({{"r", responses({{"b", {{"applyAction", "BUFFER"}}}})}}))
            .has_value());
    world.ask("a.example");
    world.answer_last({{192, 0, 2, 9}});
    world.resolver.tick(Clock::now());
    EXPECT_TRUE(world.got.empty());
    world.resolver.tick(Clock::now() + 1s);
    EXPECT_EQ(world.got.size(), 1U);

    world.ask("b.example");
    world.asked.back().answered(std::nullopt, {});
    EXPECT_EQ(world.got.back()[3] & 0x0F, kServFail) << "no server answered";
}

TEST(EasdfRules, ReportsOnceUntilTheSmfResetsIt) {
    World world;
    const auto rule = [](bool reset) {
        json report{{"applyAction", "REPORT"}, {"reportingOnceInd", true}};
        if (reset) {
            report["resetReportingOnceInd"] = true;
        }
        return context(
            {{"1",
              on_query("1", 1, "example", {{"r", report}, {"f", {{"applyAction", "FORWARD"}}}})}});
    };
    const auto id = world.resolver.create(rule(false));
    world.ask("a.example");
    world.ask("b.example");
    EXPECT_EQ(world.asked.size(), 2U);
    ASSERT_EQ(world.reports.size(), 1U);
    EXPECT_EQ(world.reports[0]["dnsQueryReport"]["fqdn"], "a.example");
    ASSERT_FALSE(world.resolver.replace(*id, rule(false)).has_value());
    world.ask("c.example");
    EXPECT_EQ(world.reports.size(), 1U);
    ASSERT_FALSE(world.resolver.replace(*id, rule(true)).has_value());
    world.ask("d.example");
    world.ask("e.example");
    EXPECT_EQ(world.reports.size(), 2U);
    EXPECT_EQ(world.resolver.get(*id), rule(false)) << "the reset counts once";
}

TEST(EasdfRules, AnswersDiscardsAndAsksAnother) {
    World world;
    const json respond{{"a",
                        {{"applyAction", "RESPOND"},
                         {"respParas", {{"easIpv4Addresses", json::array({"192.0.2.77"})}}}}}};
    const json another{
        {"a",
         {{"applyAction", "SEND_ANOTHER_DNS_QUERY"},
          {"fwdParas",
           {{"dnsServerAddressInfo",
             {{"dnsServerAddressList", json::array({json{{"ipv4Addr", "192.0.2.54"}}})}}}}}}}};
    ASSERT_TRUE(
        world.resolver
            .create(context(
                {{"1", on_query("1", 1, "common.example", respond)},
                 {"2", on_query("2", 2, "bad.example", {{"a", {{"applyAction", "DISCARD"}}}})},
                 {"3", responses(another)}}))
            .has_value());
    world.ask("common.example");
    EXPECT_EQ(world.last_addresses(), (std::vector<Bytes>{{192, 0, 2, 77}}));
    world.ask("bad.example");
    EXPECT_TRUE(world.asked.empty());
    EXPECT_EQ(world.got.size(), 1U);

    world.ask("a.example");
    for (std::size_t i = 1; i < 10 && world.got.size() == 1; ++i) {
        world.answer_last({{192, 0, 2, 9}});
    }
    EXPECT_EQ(world.got.size(), 2U) << "rules cannot make a circle";
    EXPECT_EQ(world.asked.size(), 4U);
    EXPECT_EQ(world.asked[1].servers, (std::vector<Bytes>{{192, 0, 2, 54}}));
}

TEST(EasdfRules, ABaselinePatternIsForAllContexts) {
    World world;
    const std::string path = "/base-dns-patterns/smf-1/edge";
    const auto pattern = [](const std::string& server) {
        return json{{"baseDnsMdtList",
                     {{"m",
                       {{"mdtId", "m"},
                        {"dnsQueryMdtList",
                         {{"q",
                           {{"mdtId", "q"},
                            {"fqdnPatternList", json::array({ends_with("example")})}}}}}}}}},
                    {"baseDnsAitList",
                     {{"i",
                       {{"aitId", "i"},
                        {"dnsServerAddressList", json::array({json{{"ipv4Addr", server}}})}}}}}};
    };
    const std::string uri = "https://easdf/neasdf-baselinednspattern/v1" + path;
    json rule{
        {"dnsRuleId", "1"},
        {"precedence", 1},
        {"baseDnsQueryMdtList",
         json::array({json{{"baseDnsMdtList",
                            json::array({json{{"baseDnsPatternUri", uri}, {"mdtId", "m"}}})}}})},
        {"actionList",
         {{"a",
           {{"applyAction", "FORWARD"},
            {"fwdParas",
             {{"dnsServerAddressInfo",
               {{"baseDnsAitId", {{"baseDnsPatternUri", uri}, {"aitId", "i"}}}}}}}}}}}};
    const auto unknown = world.resolver.create(context({{"1", rule}}));
    ASSERT_FALSE(unknown.has_value());
    EXPECT_EQ(unknown.error().cause, "BASELINE_DNS_PATTERN_UNKNOWN");
    EXPECT_EQ(world.resolver.put_pattern(path, pattern("192.0.2.1")), true);
    ASSERT_TRUE(world.resolver.create(context({{"1", rule}})).has_value());
    rule["baseDnsQueryMdtList"][0]["baseDnsMdtList"][0]["mdtId"] = "x";
    EXPECT_EQ(world.resolver.create(context({{"1", rule}})).error().cause,
              "BASELINE_DNS_MDT_UNKNOWN");

    world.ask("a.example");
    EXPECT_EQ(world.asked.back().servers, (std::vector<Bytes>{{192, 0, 2, 1}}));
    EXPECT_EQ(world.resolver.put_pattern(path, pattern("192.0.2.2")), false);
    world.ask("a.example");
    EXPECT_EQ(world.asked.back().servers, (std::vector<Bytes>{{192, 0, 2, 2}}));
    EXPECT_TRUE(world.resolver.remove_pattern(path));
    world.ask("a.example");
    EXPECT_TRUE(world.asked.back().servers.empty());
}

TEST(EasdfRules, OneContextForASession) {
    World world({.contexts = 2});
    const json rules{{"1", on_query("1", 1, "example", {{"a", {{"applyAction", "DISCARD"}}}})}};
    const auto first = world.resolver.create(context(rules));
    const auto second = world.resolver.create(context(rules));
    EXPECT_FALSE(world.resolver.get(*first).has_value()) << "the later one replaces it";
    EXPECT_TRUE(world.resolver.get(*second).has_value());
    auto later = context(rules);
    later["ueIpv4Addr"] = "0.0.0.0";
    const auto unspecified = world.resolver.create(later);
    ASSERT_TRUE(unspecified.has_value());
    world.ask("a.example", {0, 0, 0, 0});
    EXPECT_EQ(world.asked.size(), 1U) << "it matches nothing";
    EXPECT_EQ(world.resolver.create(later).error().status, 503);
    later["ueIpv4Addr"] = "10.45.0.9";
    ASSERT_FALSE(world.resolver.replace(*unspecified, later).has_value());
    world.ask("a.example", {10, 45, 0, 9});
    EXPECT_EQ(world.asked.size(), 1U);
    EXPECT_TRUE(world.resolver.remove(*second));
    EXPECT_FALSE(world.resolver.remove(*second));
    world.ask("a.example");
    EXPECT_EQ(world.asked.size(), 2U);
    EXPECT_EQ(world.resolver.replace(*second, later)->cause, "DNS_CONTEXT_NOT_FOUND");
}

TEST(EasdfRules, AnIpv6PhoneIsKnownByItsPrefix) {
    World world;
    auto data =
        context({{"1", on_query("1", 1, "example", {{"a", {{"applyAction", "DISCARD"}}}})}});
    data.erase("ueIpv4Addr");
    data["ueIpv6Prefix"] = "2001:db8:1:2::/64";
    ASSERT_TRUE(world.resolver.create(data).has_value());
    world.ask("a.example", address_of("2001:db8:1:2::55"));
    EXPECT_TRUE(world.asked.empty());
    world.ask("a.example", address_of("2001:db8:1:3::55"));
    EXPECT_EQ(world.asked.size(), 1U);
}

TEST(EasdfRules, RefusesRulesThatCannotBe) {
    World world;
    const auto refused = [&](const json& rule) {
        return !world.resolver.create(context({{"1", rule}})).has_value();
    };
    const auto good = on_query("1", 1, "example", kForward);
    EXPECT_FALSE(refused(good));
    auto bad = good;
    bad.erase("precedence");
    EXPECT_TRUE(refused(bad));
    bad = good;
    bad["dnsRspMdtList"] = responses(kForward)["dnsRspMdtList"];
    EXPECT_TRUE(refused(bad)) << "for queries and responses";
    bad = good;
    bad["dnsQueryMdtList"]["q"]["fqdnPatternList"][0] = json{{"regex", "("}};
    EXPECT_TRUE(refused(bad));
    bad = good;
    bad["actionList"]["a"]["applyAction"] = "RESPOND";
    EXPECT_TRUE(refused(bad)) << "without an address";
    bad["actionList"]["a"]["applyAction"] = "SING";
    EXPECT_TRUE(refused(bad));
    EXPECT_TRUE(refused(json{{"dnsMsgId", "1"}, {"actionList", kForward}}));
    EXPECT_TRUE(refused(json("x")));
    auto silent = context({{"1", on_query("1", 1, "e", {{"r", {{"applyAction", "REPORT"}}}})}});
    silent.erase("notifyUri");
    EXPECT_FALSE(world.resolver.create(silent).has_value());
}

// A DNS server of the network and the EASDF in front of it, on real sockets.
class Network : public ::testing::Test {
protected:
    boost::asio::io_context ioc;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> work =
        boost::asio::make_work_guard(ioc);
    std::vector<std::jthread> threads;
    std::optional<DnsServer> upstream;
    std::optional<DnsServer> server;
    std::atomic<int> asked = 0;

    void SetUp() override {
        for (int i = 0; i < 3; ++i) {
            threads.emplace_back([this] { ioc.run(); });
        }
        DnsServer::Config config;
        config.listen = {"127.0.0.1"};
        config.port = 0;
        start(upstream,
              config,
              [this](const Bytes&, const Bytes& packet, const DnsServer::Reply& reply) {
                  ++asked;
                  const auto name = parse(packet)->name;
                  if (name != "silent.example") {
                      reply(answer(packet,
                                   std::vector<Bytes>(name == "long.example" ? 60U : 1U,
                                                      Bytes{192, 0, 2, 7}),
                                   60));
                  }
              });
        config.servers = {{.address = {127, 0, 0, 1}, .port = closed_port()},
                          {.address = {127, 0, 0, 1}, .port = upstream->port()}};
        config.timeout = 400ms;
        start(
            server, config, [this](const Bytes& from, const Bytes& packet, DnsServer::Reply reply) {
                EXPECT_EQ(from, (Bytes{127, 0, 0, 1}));
                server->ask({}, packet, [packet, reply](const auto& out, const Bytes&) {
                    reply(out.value_or(failure(packet, kServFail)));
                });
            });
    }
    void TearDown() override {
        ioc.stop();
        threads.clear();
    }
    // The system gives a port that is free over UDP; over TCP another test may have it: once more.
    void start(std::optional<DnsServer>& one, const DnsServer::Config& config, auto handler) {
        for (int i = 0; !one; ++i) {
            try {
                one.emplace(ioc, config, handler);
            } catch (const boost::system::system_error& e) {
                if (i == 20 || e.code() != boost::asio::error::address_in_use) {
                    throw;
                }
            }
        }
    }
    unsigned short closed_port() {
        boost::asio::ip::udp::socket free(ioc, {boost::asio::ip::make_address("127.0.0.1"), 0});
        return free.local_endpoint().port();
    }
    Bytes over_udp(const Bytes& packet) {
        boost::asio::ip::udp::socket socket(ioc, {boost::asio::ip::make_address("127.0.0.1"), 0});
        const timeval limit{.tv_sec = 5, .tv_usec = 0};
        ::setsockopt(socket.native_handle(), SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
        const boost::asio::ip::udp::endpoint to(boost::asio::ip::make_address("127.0.0.1"),
                                                server->port());
        socket.send_to(boost::asio::buffer(packet), to);
        Bytes out(4096);
        const auto got = ::recv(socket.native_handle(), out.data(), out.size(), 0);
        out.resize(got > 0 ? static_cast<std::size_t>(got) : 0);
        return out;
    }
};

TEST_F(Network, AnswersOverUdpFromTheServerThatWorks) {
    const auto got = parse(over_udp(query("a.example")));
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(got->id, 0x1234) << "the number of the phone, not ours";
    EXPECT_EQ(got->addresses, (std::vector<Bytes>{{192, 0, 2, 7}}));
    EXPECT_EQ(over_udp(query("silent.example"))[3] & 0x0F, kServFail);
}

TEST_F(Network, ASilentServerIsAskedLastNextTime) {
    // Reads nothing and refuses nothing.
    const boost::asio::ip::udp::socket mute(ioc, {boost::asio::ip::make_address("127.0.0.1"), 0});
    DnsServer::Config config;
    config.servers = {{.address = {127, 0, 0, 1}, .port = mute.local_endpoint().port()},
                      {.address = {127, 0, 0, 1}, .port = upstream->port()}};
    config.timeout = 400ms;
    DnsServer asking(ioc, config, [](const Bytes&, const Bytes&, const DnsServer::Reply&) {});
    const auto took = [&] {
        const auto begin = std::chrono::steady_clock::now();
        std::promise<bool> done;
        asking.ask({}, query("a.example"), [&](const auto& out, const Bytes&) {
            done.set_value(out.has_value());
        });
        EXPECT_TRUE(done.get_future().get());
        return std::chrono::steady_clock::now() - begin;
    };
    EXPECT_GE(took(), 400ms);
    EXPECT_LT(took(), 300ms);
}

TEST_F(Network, ALongAnswerComesOverTcp) {
    const auto cut = over_udp(query("long.example"));
    ASSERT_GE(cut.size(), 12U);
    EXPECT_NE(cut[2] & 0x02, 0);
    boost::asio::ip::tcp::socket socket(ioc);
    socket.connect({boost::asio::ip::make_address("127.0.0.1"), server->port()});
    for (int i = 0; i < 2; ++i) { // the connection stays
        const auto packet = query("long.example");
        Bytes out{0, static_cast<std::uint8_t>(packet.size())};
        out.insert(out.end(), packet.begin(), packet.end());
        boost::asio::write(socket, boost::asio::buffer(out));
        Bytes length(2);
        boost::asio::read(socket, boost::asio::buffer(length));
        Bytes in(static_cast<std::size_t>(length[0]) << 8 | length[1]);
        boost::asio::read(socket, boost::asio::buffer(in));
        EXPECT_EQ(parse(in)->addresses.size(), 60U);
    }
}

TEST_F(Network, AConnectionThatSendsNothingIsClosed) {
    DnsServer::Config config;
    config.listen = {"127.0.0.1"};
    config.port = 0;
    config.idle = 1s;
    const DnsServer brief(ioc, config, [](const Bytes&, const Bytes&, const DnsServer::Reply&) {});
    boost::asio::ip::tcp::socket socket(ioc);
    socket.connect({boost::asio::ip::make_address("127.0.0.1"), brief.port()});
    const auto begin = std::chrono::steady_clock::now();
    Bytes in(1);
    boost::system::error_code ended;
    boost::asio::read(socket, boost::asio::buffer(in), ended);
    EXPECT_TRUE(ended);
    const auto took = std::chrono::steady_clock::now() - begin;
    EXPECT_GE(took, 900ms);
    EXPECT_LT(took, 5s);
}

TEST_F(Network, OnePhoneDoesNotHoldTheOthers) {
    const auto begin = std::chrono::steady_clock::now();
    std::jthread slow([this] { (void)over_udp(query("silent.example")); });
    for (int i = 0; i < 20; ++i) {
        EXPECT_TRUE(parse(over_udp(query("a.example"))).has_value());
    }
    EXPECT_LT(std::chrono::steady_clock::now() - begin, 3s);
    EXPECT_TRUE(over_udp(query("a.example")).size() > 12);
}

} // namespace
