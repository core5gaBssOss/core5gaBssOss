// ADR-0873: what an NF keeps for its next start, the UPF's repeated Session Reports, and the
// charging record of the SMF. The restarts of the real programs with a phone:
// scripts/test/restarts-in-containers.sh.

#include <boost/asio.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <poll.h>
#include <thread>
#include <unistd.h>

#include "charging_sessions.hpp"
#include "nf_config/valkey_state.hpp"
#include "no_quota.hpp"
#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"
#include "registry.hpp"
#include "report_sender.hpp"
#include "ue_context_store.hpp"

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

class MemoryMap final : public nf_config::StateMap {
public:
    void put(const std::string& key, const std::string& value) override { entries[key] = value; }
    void remove(const std::string& key) override { entries.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {entries.begin(), entries.end()};
    }
    std::map<std::string, std::string> entries;
};

smf::UsageFigure figure(std::uint32_t seqn, std::uint64_t octets, std::uint32_t urr = 1) {
    return {seqn, octets, urr, std::nullopt, std::nullopt};
}

} // namespace

TEST(ChargingSessions, AReportThatWasOnItsWayIsSentAgainWithTheSameNumber) {
    MemoryMap saved;
    std::int64_t first = 0;
    {
        smf::ChargingSessions sessions(&saved);
        sessions.set_upf("ref", "upf-1");
        sessions.created("ref");
        ASSERT_TRUE(sessions.accept("ref", 7, figure(1, 18000), true));
        const auto update = sessions.begin_update("ref", figure(1, 18000), false);
        ASSERT_TRUE(update.has_value());
        EXPECT_FALSE(update->repeated);
        EXPECT_EQ(update->invocation, 2);
        first = update->invocation;
    } // killed before the CHF's answer
    smf::ChargingSessions sessions(&saved);
    EXPECT_EQ(sessions.upf("ref"), "upf-1");
    const auto unfinished = sessions.unfinished();
    ASSERT_EQ(unfinished.size(), 1u);
    EXPECT_EQ(unfinished[0].cp_seid, 7u);
    EXPECT_EQ(unfinished[0].report.total_volume_octets, 18000u);
    const auto again = sessions.begin_update("ref", unfinished[0].report, false);
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->invocation, first);
    EXPECT_TRUE(again->repeated);
    sessions.charged("ref", unfinished[0].report);
    EXPECT_TRUE(sessions.unfinished().empty());
    EXPECT_EQ(sessions.next_invocation("ref"), first + 1);
    ASSERT_EQ(sessions.last_usage("ref").size(), 1u);
    EXPECT_EQ(sessions.last_usage("ref")[0].total_volume_octets, 18000u);
    sessions.remove("ref");
    EXPECT_TRUE(saved.entries.empty());
}

TEST(ChargingSessions, ARepeatedReportIsTakenOnceAlsoOverARestart) {
    MemoryMap saved;
    {
        smf::ChargingSessions sessions(&saved);
        sessions.created("ref");
        EXPECT_TRUE(sessions.accept("ref", 7, figure(2, 200), false));
        EXPECT_FALSE(sessions.accept("ref", 7, figure(2, 200), false));
        EXPECT_TRUE(sessions.accept("ref", 7, figure(1, 100), false));   // late, but new
        EXPECT_TRUE(sessions.accept("ref", 7, figure(2, 50, 2), false)); // another URR
    }
    smf::ChargingSessions sessions(&saved);
    EXPECT_FALSE(sessions.accept("ref", 7, figure(2, 200), false));
    EXPECT_FALSE(sessions.accept("ref", 7, figure(1, 100), false));
    EXPECT_FALSE(sessions.accept("gone", 7, figure(1, 100), false));
}

// ADR-0878: with an uplink classifier two UPFs count, each its own rating groups.
TEST(ChargingSessions, EachRatingGroupNamesTheUpfThatCountsItAlsoAfterARestart) {
    MemoryMap saved;
    {
        smf::ChargingSessions sessions(&saved);
        sessions.set_upf("ref", "central");
        sessions.created("ref");
        sessions.set_local_upf("ref", "near", {2});
    }
    smf::ChargingSessions sessions(&saved);
    EXPECT_EQ(sessions.upf("ref", 1), "central");
    EXPECT_EQ(sessions.upf("ref", 2), "near");
    EXPECT_FALSE(sessions.upf("gone", 2).has_value());
}

// ADR-0889: the numbers of the requests that a CHF got have no hole, also after it was away.
TEST(ChargingSessions, ANumberThatNoChfGotIsUsedAgain) {
    MemoryMap saved;
    {
        smf::ChargingSessions sessions(&saved);
        sessions.created("ref");
        ASSERT_TRUE(sessions.accept("ref", 7, figure(1, 18000), true));
        ASSERT_EQ(sessions.begin_update("ref", figure(1, 18000), false)->invocation, 2);
        sessions.not_charged("ref", figure(1, 18000), false);
        sessions.never_arrived("ref", 2);
        sessions.never_arrived("gone", 2);
    }
    smf::ChargingSessions sessions(&saved);
    EXPECT_EQ(sessions.next_invocation("ref"), 2);
    EXPECT_EQ(sessions.next_invocation("ref"), 3);
    sessions.never_arrived("ref", 2); // 3 is out already
    EXPECT_EQ(sessions.next_invocation("ref"), 4);
}

// ADR-0891: a report without an answer from the CHF waits, in its place.
TEST(ChargingSessions, AReportWithoutAnAnswerIsSentAgainAlsoAfterARestart) {
    MemoryMap saved;
    {
        smf::ChargingSessions sessions(&saved);
        sessions.created("ref");
        ASSERT_TRUE(sessions.accept("ref", 7, figure(1, 100), false));
        ASSERT_TRUE(sessions.accept("ref", 7, figure(2, 50), false));
        EXPECT_TRUE(sessions.has_later("ref", figure(1, 100)));
        EXPECT_FALSE(sessions.has_later("ref", figure(2, 50)));
        // No CHF got it: a new request, with what an earlier interval left.
        sessions.carry("ref", 5);
        ASSERT_EQ(sessions.begin_update("ref", figure(1, 100), true)->octets, 105U);
        sessions.try_again("ref", figure(1, 100), /*may_have_arrived=*/false);
        const auto second = sessions.begin_update("ref", figure(1, 100), true);
        EXPECT_EQ(second->invocation, 2);
        EXPECT_EQ(second->octets, 105U);
        EXPECT_FALSE(second->repeated);
        // A CHF may have it: the same request.
        sessions.try_again("ref", figure(1, 100), /*may_have_arrived=*/true);
        EXPECT_TRUE(sessions.begin_update("ref", figure(1, 100), true)->repeated);
    }
    smf::ChargingSessions sessions(&saved);
    const auto waiting = sessions.unfinished("ref");
    ASSERT_EQ(waiting.size(), 2U);
    EXPECT_EQ(waiting.front().report.ur_seqn, 1U);
    const auto again = sessions.begin_update("ref", figure(1, 100), true);
    EXPECT_EQ(again->invocation, 2);
    EXPECT_EQ(again->octets, 105U);
    sessions.charged("ref", figure(1, 100));
    EXPECT_EQ(sessions.begin_update("ref", figure(2, 50), true)->invocation, 3);
}

// ADR-0803: usage that no request carried goes with the next one, once.
TEST(ChargingSessions, AnUnchargedIntervalIsCarriedOnceToTheSessionsNextRequest) {
    MemoryMap saved;
    auto timed = figure(1, 700);
    timed.duration_s = 30;
    {
        smf::ChargingSessions sessions(&saved);
        sessions.created("ref");
        ASSERT_TRUE(sessions.accept("ref", 7, timed, false));
        ASSERT_TRUE(sessions.begin_update("ref", timed, true).has_value());
        sessions.not_charged("ref", timed, true);
        sessions.carry("ref", 300, 12);
    }
    smf::ChargingSessions sessions(&saved);
    ASSERT_TRUE(sessions.accept("ref", 7, figure(2, 1), false));
    const auto update = sessions.begin_update("ref", figure(2, 1), true);
    ASSERT_TRUE(update.has_value());
    EXPECT_EQ(update->octets, 1001u);
    EXPECT_EQ(update->seconds, 42u);
    EXPECT_EQ(sessions.take_carried("ref"), (std::pair<std::uint64_t, std::uint64_t>{0, 0}));
    sessions.not_charged("ref", figure(2, 1), true);
    EXPECT_EQ(sessions.take_carried("ref"), (std::pair<std::uint64_t, std::uint64_t>{1001, 42}));
}

TEST(BlockedFlows, ARestartKeepsThemAndAsksAtOnce) {
    MemoryMap saved;
    const auto now = smf::no_quota::BlockedFlows::Clock::now();
    {
        smf::no_quota::BlockedFlows flows(&saved);
        flows.block({5, 1, 900}, now + 1h);
        flows.block({5, 2, 800}, now + 1h);
        flows.block({6, 1, 700}, now + 1h);
        flows.unblock(6, 1);
        EXPECT_TRUE(flows.take_due(now, 1h).empty());
    }
    smf::no_quota::BlockedFlows flows(&saved);
    const auto due = flows.take_due(smf::no_quota::BlockedFlows::Clock::now(), 1h);
    ASSERT_EQ(due.size(), 2u);
    EXPECT_EQ(due[0].reported_octets, 900u);
    flows.forget_session(5);
    EXPECT_TRUE(saved.entries.empty());
}

TEST(NrfState, ProfilesAndSubscriptionsSurviveARestart) {
    MemoryMap profiles;
    MemoryMap subscriptions;
    {
        nrf::NfRegistry registry(&profiles);
        registry.put("a", {{"nfType", "UPF"}, {"heartBeatTimer", 1}});
        registry.put("b", {{"nfType", "SMF"}});
        registry.remove("b");
        nrf::SubscriptionRegistry subs(&subscriptions);
        subs.create({{"nfStatusNotificationUri", "https://x"}}, "https://nrf");
        const auto second = subs.create({{"nfStatusNotificationUri", "https://y"}});
        subs.remove(second.at("subscriptionId").get<std::string>());
    }
    nrf::NfRegistry registry(&profiles);
    EXPECT_EQ(registry.search_by_type("UPF").size(), 1u);
    EXPECT_FALSE(registry.get("b").has_value());
    EXPECT_TRUE(registry.sweep_expired(0s).empty()); // a second from now, not at once
    std::this_thread::sleep_for(1100ms);
    EXPECT_EQ(registry.sweep_expired(0s).size(), 1u);
    EXPECT_TRUE(profiles.entries.empty());
    nrf::SubscriptionRegistry subs(&subscriptions, 100);
    const auto active = subs.active(0);
    ASSERT_EQ(active.size(), 1u);
    EXPECT_EQ(active[0].api_root, "https://nrf");
    EXPECT_EQ(subs.create(nlohmann::json::object()).at("subscriptionId"), "100");
}

TEST(AmfState, UeContextsSurviveARestart) {
    MemoryMap saved;
    {
        amf::UeContextStore contexts(&saved);
        contexts.put("imsi-1", {{"smContextRefs", {{"1", "smctx-1"}}}});
        contexts.put("imsi-2", nlohmann::json::object());
        contexts.remove("imsi-2");
    }
    amf::UeContextStore contexts(&saved);
    EXPECT_EQ(contexts.size(), 1u);
    EXPECT_EQ(contexts.get("imsi-1")->at("smContextRefs").at("1"), "smctx-1");
}

namespace {

std::string valkey_url() {
    const char* url = std::getenv("AMF_REDIS_URL");
    return url != nullptr ? url : "tcp://127.0.0.1:6379";
}

// Its port: CI's Valkey is not on 6379.
unsigned short valkey_port() {
    const auto url = valkey_url(); // tcp://host:port
    return static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
}

nf_config::RedisRouter router(const std::string& url) {
    return nf_config::RedisRouter(std::make_shared<sw::redis::Redis>(url));
}

} // namespace

TEST(ValkeyState, AMapIsReadBackAndIdsNeverComeAgain) {
    const auto name = "test-" + std::to_string(::getpid());
    std::uint64_t id = 0;
    {
        nf_config::NfState state(router(valkey_url()), name);
        EXPECT_EQ(state.instance_id("first"), "first");
        id = state.first_id();
        auto* map = state.map("things");
        for (int i = 0; i < 300; ++i) { // more than one bucket
            map->put("k" + std::to_string(i), "v" + std::to_string(i));
        }
        map->remove("k7");
    }
    nf_config::NfState state(router(valkey_url()), name);
    EXPECT_EQ(state.instance_id("second"), "first");
    EXPECT_GT(state.first_id(), id + 1'000'000);
    auto* map = state.map("things");
    auto all = map->load();
    EXPECT_EQ(all.size(), 299u);
    for (const auto& [key, value] : all) {
        EXPECT_EQ(key.substr(1), value.substr(1));
        map->remove(key);
    }
    EXPECT_TRUE(map->load().empty());
    router(valkey_url()).with([&](auto& r) { return r.del(name + ":starts"); });
    router(valkey_url()).with([&](auto& r) { return r.del(name + ":instance-id"); });
}

// A Valkey that goes away and comes back: a TCP relay before the real one, closed for a second.
TEST(ValkeyState, WhatValkeyMissedIsWrittenWhenItIsBack) {
    namespace asio = boost::asio;
    using tcp = asio::ip::tcp;
    struct Relay {
        explicit Relay(unsigned short port) {
            acceptor.open(tcp::v4());
            acceptor.set_option(tcp::acceptor::reuse_address(true));
            acceptor.bind({asio::ip::address_v4::loopback(), port});
            acceptor.listen();
            accept();
            thread = std::thread([this] { ioc.run(); });
        }
        ~Relay() {
            ioc.stop();
            thread.join();
        }
        void accept() {
            acceptor.async_accept([this](auto ec, tcp::socket in) {
                if (ec) {
                    return;
                }
                auto a = std::make_shared<tcp::socket>(std::move(in));
                auto b = std::make_shared<tcp::socket>(ioc);
                boost::system::error_code refused;
                b->connect({asio::ip::address_v4::loopback(), valkey_port()}, refused);
                if (refused) { // the caller sees a closed connection
                    accept();
                    return;
                }
                pump(a, b);
                pump(b, a);
                accept();
            });
        }
        void pump(std::shared_ptr<tcp::socket> from, std::shared_ptr<tcp::socket> to) {
            auto buffer = std::make_shared<std::array<char, 4096>>();
            from->async_read_some(asio::buffer(*buffer), [=, this](auto ec, std::size_t n) {
                if (ec) {
                    return;
                }
                boost::system::error_code ignored;
                asio::write(*to, asio::buffer(*buffer, n), ignored);
                pump(from, to);
            });
        }
        asio::io_context ioc;
        tcp::acceptor acceptor{ioc};
        std::thread thread;
    };
    const auto name = "test-relay-" + std::to_string(::getpid());
    const auto url = std::string("tcp://127.0.0.1:16399?socket_timeout=1s&connect_timeout=1s");
    auto relay = std::make_unique<Relay>(16399);
    {
        nf_config::ValkeyMap map(router(url), name);
        map.put("a", "1");
        map.put("b", "1");
        relay.reset();
        map.put("a", "2");
        map.put("a", "3");
        map.remove("b");
        map.put("c", "1");
        EXPECT_EQ(map.waiting(), 3u);
        relay = std::make_unique<Relay>(16399);
        for (int i = 0; i < 100 && map.waiting() > 0; ++i) {
            std::this_thread::sleep_for(100ms);
        }
        EXPECT_EQ(map.waiting(), 0u);
    }
    nf_config::ValkeyMap map(router(valkey_url()), name);
    auto all = map.load();
    std::map<std::string, std::string> found(all.begin(), all.end());
    EXPECT_EQ(found, (std::map<std::string, std::string>{{"a", "3"}, {"c", "1"}}));
    map.remove("a");
    map.remove("c");
}

namespace {

// The SMF's side of N4 on a free port.
class Peer {
public:
    using udp = boost::asio::ip::udp;
    Peer() : socket_(ioc_, udp::endpoint(boost::asio::ip::address_v4::loopback(), 0)) {}
    udp::endpoint endpoint() { return socket_.local_endpoint(); }
    std::optional<std::vector<std::uint8_t>> receive(std::chrono::milliseconds within) {
        pollfd p{.fd = socket_.native_handle(), .events = POLLIN, .revents = 0};
        if (::poll(&p, 1, static_cast<int>(within.count())) <= 0) {
            return std::nullopt;
        }
        std::vector<std::uint8_t> bytes(2048);
        bytes.resize(socket_.receive_from(boost::asio::buffer(bytes), sender_));
        return bytes;
    }
    void answer(std::uint32_t sequence) {
        std::vector<std::uint8_t> ies;
        pfcp_core::encode_ie(ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                             pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
        pfcp_core::Header header;
        header.has_seid = true;
        header.message_type = pfcp_core::MessageType::SessionReportResponse;
        header.sequence_number = sequence;
        auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
        pdu.insert(pdu.end(), ies.begin(), ies.end());
        socket_.send_to(boost::asio::buffer(pdu), sender_);
    }

private:
    boost::asio::io_context ioc_;
    udp::socket socket_;
    udp::endpoint sender_;
};

bool soon(const std::function<bool()>& condition) {
    for (int i = 0; i < 100; ++i) {
        if (condition()) {
            return true;
        }
        std::this_thread::sleep_for(20ms);
    }
    return false;
}

} // namespace

// TS 29.244 6.4.
TEST(UpfReportSender, ARequestIsRepeatedUnchangedUntilItsAnswer) {
    Peer smf;
    upf::ReportSender sender(300ms, 20);
    const std::vector<std::uint8_t> request{1, 2, 3, 4};
    sender.send(smf.endpoint(), 9, request);
    EXPECT_EQ(smf.receive(1s), request);
    EXPECT_EQ(smf.receive(1s), request);
    smf.answer(8); // of another request
    EXPECT_EQ(smf.receive(1s), request);
    smf.answer(9);
    EXPECT_TRUE(soon([&] { return sender.unanswered() == 0; }));
    while (smf.receive(0ms).has_value()) {
    }
    EXPECT_FALSE(smf.receive(700ms).has_value());
}

// ADR-0951: the v0.4.0 pilot had address translation on the SMF's requests, and every report went
// to the translated address.
TEST(UpfReportSender, ReportsGoToTheAddressOfTheCpFSeid) {
    using boost::asio::ip::make_address;
    using boost::asio::ip::make_address_v4;
    const upf::ReportSender::Endpoint translated(make_address("192.0.2.17"), 8806);
    const upf::ReportSender::Endpoint local(make_address("127.0.0.1"), 8806);
    EXPECT_EQ(upf::report_target(translated, make_address_v4("198.51.100.1")),
              upf::ReportSender::Endpoint(make_address("198.51.100.1"), 8806));
    EXPECT_EQ(upf::report_target(local, make_address_v4("127.0.0.1")), local);
    // Addresses at which nobody else can be reached.
    EXPECT_EQ(upf::report_target(translated, make_address_v4("0.0.0.0")), translated);
    EXPECT_EQ(upf::report_target(translated, make_address_v4("127.0.0.1")), translated);
}

TEST(UpfReportSender, ItGivesUpAfterN1RepetitionsAndRepeatsAtOnceForASmfThatIsBack) {
    Peer smf;
    upf::ReportSender sender(200ms, 2);
    sender.send(smf.endpoint(), 9, {1});
    for (int i = 0; i < 3; ++i) {
        EXPECT_TRUE(smf.receive(1s).has_value());
    }
    EXPECT_FALSE(smf.receive(600ms).has_value());
    EXPECT_EQ(sender.unanswered(), 0u);

    upf::ReportSender slow(1h, 2);
    slow.send(smf.endpoint(), 10, {2});
    EXPECT_TRUE(smf.receive(1s).has_value());
    slow.repeat_for(smf.endpoint());
    EXPECT_TRUE(smf.receive(1s).has_value());
    slow.forget(smf.endpoint());
    EXPECT_EQ(slow.unanswered(), 0u);
}
