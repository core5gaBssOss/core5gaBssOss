// ADR-0929 (N19, TS 23.501 5.8.2.13, TS 29.244 5.23): the SMF's group-level N4 sessions, read and
// applied by the UPF's own code. Each fake UPF here has the UPF's real table of rules.

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "downlink_rule.hpp"
#include "nf_config/state_map.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "vn.hpp"
#include "vn_groups.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using upf::vn::Discard;
using upf::vn::ToMember;
using upf::vn::ToN6;
using upf::vn::Tunnel;
using Ipv4 = std::array<std::uint8_t, 4>;
using Bytes = std::vector<std::uint8_t>;

const json kSlice{{"sst", 1}, {"sd", "00000A"}};
constexpr const char* kUpfA = "192.0.2.1";
constexpr const char* kUpfB = "192.0.2.2";
constexpr const char* kUpfC = "192.0.2.3";

Bytes packet(const Ipv4& from, const Ipv4& to) {
    Bytes p(28, 0);
    p[0] = 0x45;
    p[3] = 28;
    p[9] = 17;
    std::copy(from.begin(), from.end(), p.begin() + 12);
    std::copy(to.begin(), to.end(), p.begin() + 16);
    return p;
}

// The UPFs, by their address on N4. The last octet of the address is also in the TEIDs.
struct Network {
    struct Upf {
        upf::vn::Table table;
        std::uint64_t next_seid = 1;
        std::uint32_t next_teid = 0;
        std::uint32_t next_session = 0x900;
    };
    std::map<std::string, Upf> upfs;
    std::vector<std::string> log;
    std::size_t largest_request = 0;
    int refuse_modifications = 0;
    bool silent = false;

    Upf& at(const std::string& ip) {
        auto [it, added] = upfs.try_emplace(ip);
        if (added) {
            it->second.next_teid = (static_cast<std::uint32_t>(ip.back() - '0') << 16) + 1;
        }
        return it->second;
    }

    smf::vn::N4 n4() {
        return {
            .establish = [this](const std::string& ip,
                                const Bytes& rules) -> std::optional<smf::vn::Established> {
                log.push_back("establish " + ip);
                if (silent) {
                    return std::nullopt;
                }
                EXPECT_TRUE(upf::vn::is_group_session(rules));
                auto& u = at(ip);
                const auto seid = u.next_seid++;
                const auto parsed = upf::vn::rules_from(rules);
                EXPECT_TRUE(parsed.has_value());
                const auto change = u.table.apply(seid, *parsed, u.next_teid);
                EXPECT_TRUE(change.ok);
                EXPECT_EQ(change.n19_teids.size(), 1u);
                EXPECT_EQ(change.n19_teids.at(0).first, smf::vn::kN19PdrId);
                return smf::vn::Established{seid,
                                            {change.n19_teids.at(0).second, {192, 0, 2, last(ip)}}};
            },
            .modify =
                [this](const std::string& ip, std::uint64_t seid, const Bytes& rules) {
                    log.push_back("modify " + ip);
                    largest_request = std::max(largest_request, rules.size());
                    if (refuse_modifications > 0) {
                        --refuse_modifications;
                        return false;
                    }
                    auto& u = at(ip);
                    const auto parsed = upf::vn::rules_from(rules);
                    return parsed.has_value() && u.table.has_group(seid) &&
                           u.table.apply(seid, *parsed, u.next_teid).ok;
                },
            .remove =
                [this](const std::string& ip, std::uint64_t seid) {
                    log.push_back("remove " + ip);
                    at(ip).table.remove_group(seid);
                    return !silent;
                },
        };
    }

    static std::uint8_t last(const std::string& ip) {
        return static_cast<std::uint8_t>(ip.back() - '0');
    }

    // The member's own N4 session at its UPF, with the SMF's own rules for it.
    std::uint32_t
    phone(const std::string& ip, const std::string& instance, const Ipv4& ue, bool n6) {
        auto& u = at(ip);
        const auto teid = u.next_session++;
        u.table.set_member_uplink(teid, {1, instance});
        const auto downlink = upf::vn::member_downlink_from(
            smf::build_downlink_rule_ies(0x11,
                                         {127, 0, 0, 3},
                                         pfcp_core::UeAddresses(ue, std::nullopt),
                                         9,
                                         1,
                                         true,
                                         std::nullopt,
                                         smf::VnMember{instance, n6}));
        EXPECT_TRUE(downlink.has_value());
        if (downlink.has_value()) {
            u.table.set_member_downlink(teid, *downlink);
        }
        return teid;
    }
};

// Follows a packet from a member through the UPFs. The session it ends at, 0 for N6, or none.
std::optional<std::uint32_t>
follow(Network& net, const std::string& ip, std::uint32_t from_session, const Bytes& p) {
    const auto group = net.at(ip).table.instance_of(from_session, std::nullopt);
    if (!group.has_value()) {
        ADD_FAILURE() << "the session is in no group";
        return std::nullopt;
    }
    auto decision = net.at(ip).table.decide(*group, p, /*from_n19=*/false);
    if (const auto* tunnel = std::get_if<Tunnel>(&decision); tunnel != nullptr) {
        auto& other = net.at("192.0.2." + std::to_string(tunnel->ipv4[3])).table;
        const auto there = other.instance_of_tunnel(tunnel->teid);
        if (!there.has_value()) {
            ADD_FAILURE() << "no such N19 tunnel at the other UPF";
            return std::nullopt;
        }
        EXPECT_EQ(there, group);
        decision = other.decide(*there, p, /*from_n19=*/true);
        EXPECT_FALSE(std::holds_alternative<Tunnel>(decision)) << "a loop between UPFs";
    }
    if (const auto* member = std::get_if<ToMember>(&decision); member != nullptr) {
        return member->session_teid;
    }
    return std::holds_alternative<ToN6>(decision) ? std::optional(0U) : std::nullopt;
}

struct Memory final : nf_config::StateMap {
    std::map<std::string, std::string> items;
    void put(const std::string& key, const std::string& value) override { items[key] = value; }
    void remove(const std::string& key) override { items.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {items.begin(), items.end()};
    }
};

std::vector<smf::vn::Group> two_groups() {
    return {{"plant-1", "plant", kSlice, /*n6=*/false},
            {"office-1", "office", kSlice, /*n6=*/true}};
}

constexpr Ipv4 kAnna{10, 60, 0, 1};
constexpr Ipv4 kBen{10, 60, 0, 2};
constexpr Ipv4 kCleo{10, 60, 0, 3};
constexpr Ipv4 kServer{198, 51, 100, 7};

} // namespace

TEST(VnGroups, TheSettingsAreReadAndCheckedOneByOne) {
    const json good{
        {"network_instance", "plant-1"}, {"dnn", "plant"}, {"snssai", kSlice}, {"n6", false}};
    const auto read = smf::vn::parse_settings({{"vn_groups", {good}}});
    ASSERT_TRUE(read.has_value()) << read.error();
    ASSERT_EQ(read->size(), 1u);
    EXPECT_EQ(read->at(0).instance, "plant-1");
    EXPECT_TRUE(smf::vn::parse_settings(json::object())->empty());

    auto same_network = good;
    same_network["network_instance"] = "plant-2";
    same_network["snssai"]["sd"] = "00000a"; // the same slice
    EXPECT_FALSE(
        smf::vn::parse_settings({{"vn_groups", json::array({good, same_network})}}).has_value());
    auto same_name = good;
    same_name["dnn"] = "other";
    EXPECT_FALSE(
        smf::vn::parse_settings({{"vn_groups", json::array({good, same_name})}}).has_value());
    for (const char* key : {"network_instance", "dnn", "snssai", "n6"}) {
        auto without = good;
        without.erase(key);
        EXPECT_FALSE(smf::vn::parse_settings({{"vn_groups", json::array({without})}}).has_value())
            << key;
    }
    auto misspelt = good;
    misspelt["n_6"] = true;
    EXPECT_FALSE(smf::vn::parse_settings({{"vn_groups", json::array({misspelt})}}).has_value());

    Network net;
    const smf::vn::Groups groups(two_groups(), net.n4(), nullptr);
    ASSERT_NE(groups.group_of("plant", {{"sst", 1}, {"sd", "00000a"}}), nullptr);
    EXPECT_EQ(groups.group_of("plant", {{"sst", 1}}), nullptr);
    EXPECT_EQ(groups.group_of("internet", kSlice), nullptr);
}

TEST(VnGroups, MembersReachEachOtherAtOneUpfAndOverN19) {
    Network net;
    smf::vn::Groups groups(two_groups(), net.n4(), nullptr);
    const auto anna = net.phone(kUpfA, "plant-1", kAnna, false);
    const auto ben = net.phone(kUpfA, "plant-1", kBen, false);
    const auto cleo = net.phone(kUpfB, "plant-1", kCleo, false);
    groups.add("anna", "plant-1", kUpfA, kAnna);
    groups.add("ben", "plant-1", kUpfA, kBen);
    groups.add("cleo", "plant-1", kUpfB, kCleo);
    ASSERT_TRUE(groups.synchronize());

    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kBen)), ben);
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kCleo)), cleo);
    EXPECT_EQ(follow(net, kUpfB, cleo, packet(kCleo, kAnna)), anna);
    // The group has nothing on N6: neither out nor in.
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kServer)), std::nullopt);
    EXPECT_TRUE(net.at(kUpfA).table.closed_to_n6(anna));

    // Nothing to do, nothing sent.
    net.log.clear();
    EXPECT_TRUE(groups.synchronize());
    EXPECT_TRUE(net.log.empty());

    groups.remove("cleo");
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kCleo)), std::nullopt);
    EXPECT_TRUE(net.at(kUpfB).table.groups().empty()) << "a session without a member";
    EXPECT_EQ(net.at(kUpfA).table.remote_members(), 0u);
}

TEST(VnGroups, AGroupWithDevicesOnN6HasItsOtherPacketsThere) {
    Network net;
    smf::vn::Groups groups(two_groups(), net.n4(), nullptr);
    const auto anna = net.phone(kUpfA, "office-1", kAnna, true);
    groups.add("anna", "office-1", kUpfA, kAnna);
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kServer)), 0U);
    EXPECT_FALSE(net.at(kUpfA).table.closed_to_n6(anna));
}

TEST(VnGroups, OneGroupDoesNotReachAnother) {
    Network net;
    smf::vn::Groups groups(two_groups(), net.n4(), nullptr);
    const auto anna = net.phone(kUpfA, "plant-1", kAnna, false);
    net.phone(kUpfA, "office-1", kBen, true);
    net.phone(kUpfB, "office-1", kCleo, true);
    groups.add("anna", "plant-1", kUpfA, kAnna);
    groups.add("ben", "office-1", kUpfA, kBen);
    groups.add("cleo", "office-1", kUpfB, kCleo);
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kBen)), std::nullopt);
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kCleo)), std::nullopt);
}

TEST(VnGroups, AMemberThatMovesToAnotherUpfIsFoundThere) {
    Network net;
    smf::vn::Groups groups(two_groups(), net.n4(), nullptr);
    const auto anna = net.phone(kUpfA, "plant-1", kAnna, false);
    net.phone(kUpfB, "plant-1", kCleo, false);
    groups.add("anna", "plant-1", kUpfA, kAnna);
    groups.add("cleo", "plant-1", kUpfB, kCleo);
    ASSERT_TRUE(groups.synchronize());
    const auto moved = net.phone(kUpfC, "plant-1", kCleo, false);
    groups.add("cleo", "plant-1", kUpfC, kCleo);
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kCleo)), moved);
}

TEST(VnGroups, AHundredMembersGoInRequestsThatFitOnePacket) {
    Network net;
    smf::vn::Groups groups(two_groups(), net.n4(), nullptr);
    const auto anna = net.phone(kUpfA, "plant-1", kAnna, false);
    groups.add("anna", "plant-1", kUpfA, kAnna);
    std::map<std::uint8_t, std::uint32_t> sessions;
    for (std::uint8_t i = 100; i < 200; ++i) {
        const Ipv4 ue{10, 60, 1, i};
        sessions[i] = net.phone(i % 2 == 0 ? kUpfB : kUpfC, "plant-1", ue, false);
        groups.add("m" + std::to_string(i), "plant-1", i % 2 == 0 ? kUpfB : kUpfC, ue);
    }
    ASSERT_TRUE(groups.synchronize());
    EXPECT_LT(net.largest_request, 1400u);
    for (const auto& [i, session] : sessions) {
        EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, {10, 60, 1, i})), session);
    }
    // Half of them go, and their rule IDs are used again.
    for (std::uint8_t i = 100; i < 200; i = static_cast<std::uint8_t>(i + 2)) {
        groups.remove("m" + std::to_string(i));
    }
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(net.at(kUpfA).table.remote_members(), 50u);
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, {10, 60, 1, 100})), std::nullopt);
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, {10, 60, 1, 101})), sessions[101]);
}

TEST(VnGroups, ALostUpfGoesFromTheRulesOfTheOthers) {
    Network net;
    Memory state;
    smf::vn::Groups groups(two_groups(), net.n4(), &state);
    const auto anna = net.phone(kUpfA, "plant-1", kAnna, false);
    net.phone(kUpfB, "plant-1", kCleo, false);
    groups.add("anna", "plant-1", kUpfA, kAnna);
    groups.add("cleo", "plant-1", kUpfB, kCleo);
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(state.items.size(), 2u);

    groups.upf_lost(kUpfB);
    net.log.clear();
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(net.log, std::vector<std::string>{"modify 192.0.2.1"}) << "asked the lost UPF";
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kCleo)), std::nullopt);
    EXPECT_EQ(state.items.size(), 1u);

    // It is there again, empty, and the phone too.
    net.upfs.erase(kUpfB);
    const auto cleo = net.phone(kUpfB, "plant-1", kCleo, false);
    groups.add("cleo", "plant-1", kUpfB, kCleo);
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kCleo)), cleo);
}

TEST(VnGroups, AfterARestartOfTheSmfNewSessionsReplaceTheOldOnes) {
    Network net;
    Memory state;
    const auto anna = net.phone(kUpfA, "plant-1", kAnna, false);
    const auto cleo = net.phone(kUpfB, "plant-1", kCleo, false);
    {
        smf::vn::Groups before(two_groups(), net.n4(), &state);
        before.add("anna", "plant-1", kUpfA, kAnna);
        before.add("cleo", "plant-1", kUpfB, kCleo);
        ASSERT_TRUE(before.synchronize());
    }
    net.log.clear();
    smf::vn::Groups groups(two_groups(), net.n4(), &state);
    groups.add("anna", "plant-1", kUpfA, kAnna);
    groups.add("cleo", "plant-1", kUpfB, kCleo);
    ASSERT_TRUE(groups.synchronize());
    ASSERT_GE(net.log.size(), 6u);
    EXPECT_EQ(net.log[0], "establish 192.0.2.1") << "the old rules went before the new ones came";
    EXPECT_EQ(net.at(kUpfA).table.groups().size(), 1u);
    EXPECT_EQ(net.at(kUpfB).table.groups().size(), 1u);
    EXPECT_EQ(state.items.size(), 2u);
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kCleo)), cleo);
}

TEST(VnGroups, WhatAUpfRefusesIsMadeAnewInTheNextRound) {
    Network net;
    smf::vn::Groups groups(two_groups(), net.n4(), nullptr);
    const auto anna = net.phone(kUpfA, "plant-1", kAnna, false);
    const auto cleo = net.phone(kUpfB, "plant-1", kCleo, false);
    groups.add("anna", "plant-1", kUpfA, kAnna);
    groups.add("cleo", "plant-1", kUpfB, kCleo);
    net.refuse_modifications = 1;
    EXPECT_FALSE(groups.synchronize());
    ASSERT_TRUE(groups.synchronize());
    EXPECT_EQ(net.at(kUpfA).table.groups().size(), 1u);
    EXPECT_EQ(follow(net, kUpfA, anna, packet(kAnna, kCleo)), cleo);
    EXPECT_EQ(follow(net, kUpfB, cleo, packet(kCleo, kAnna)), anna);
}

TEST(VnGroups, AUpfThatDoesNotAnswerIsAskedAgainByTheThread) {
    Network net;
    net.silent = true;
    smf::vn::Groups groups(two_groups(), net.n4(), nullptr, std::chrono::milliseconds(10));
    groups.add("anna", "plant-1", kUpfA, kAnna);
    groups.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    groups.stop();
    EXPECT_GT(net.log.size(), 2u);
    EXPECT_LT(net.log.size(), 60u);
}

TEST(VnTable, TheUpfTakesAllRulesOfARequestOrNone) {
    upf::vn::Table table;
    std::uint32_t next_teid = 7;
    const smf::vn::Group group{"plant-1", "plant", kSlice, false};
    ASSERT_TRUE(table.apply(1, *upf::vn::rules_from(smf::vn::group_rules(group)), next_teid).ok);
    EXPECT_EQ(next_teid, 8u);
    const auto apply = [&](const smf::vn::GroupChange& change) {
        return table.apply(1, *upf::vn::rules_from(smf::vn::change_rules(group, change)), next_teid)
            .ok;
    };
    const smf::vn::PeerRule peer{10, {0x99, {192, 0, 2, 2}}};
    EXPECT_FALSE(
        apply({.remove_pdrs = {}, .remove_fars = {}, .peers = {}, .members = {{10, kCleo, 10}}}))
        << "no such FAR";
    EXPECT_FALSE(apply({.remove_pdrs = {77}, .remove_fars = {}, .peers = {peer}, .members = {}}));
    EXPECT_EQ(table.remote_members(), 0u);
    EXPECT_TRUE(apply(
        {.remove_pdrs = {}, .remove_fars = {}, .peers = {peer}, .members = {{10, kCleo, 10}}}))
        << "a refused request left something";
    EXPECT_FALSE(apply({.remove_pdrs = {}, .remove_fars = {10}, .peers = {}, .members = {}}))
        << "a FAR that a PDR needs";

    table.set_limit(1);
    EXPECT_FALSE(
        apply({.remove_pdrs = {}, .remove_fars = {}, .peers = {}, .members = {{11, kBen, 10}}}));
    EXPECT_TRUE(
        apply({.remove_pdrs = {10}, .remove_fars = {}, .peers = {}, .members = {{11, kBen, 10}}}));
}

TEST(VnTable, OnlyAGroupSessionIsTakenForOne) {
    const auto downlink = smf::build_downlink_rule_ies(
        0x11, {127, 0, 0, 3}, pfcp_core::UeAddresses(kAnna, std::nullopt), 9, 1, true);
    EXPECT_FALSE(upf::vn::member_downlink_from(downlink).has_value());
    EXPECT_FALSE(upf::vn::is_group_session(downlink));
    EXPECT_FALSE(upf::vn::is_group_session({0, 1}));
    EXPECT_FALSE(upf::vn::rules_from(downlink).has_value()) << "a QER in a group session";
}

TEST(VnTable, TheMemberSessionsRulesSayWhereItsPacketsComeFrom) {
    const auto rules = [](bool n6) {
        return upf::vn::member_downlink_from(
            smf::build_downlink_rule_ies(0x11,
                                         {127, 0, 0, 3},
                                         pfcp_core::UeAddresses(kAnna, std::nullopt),
                                         9,
                                         1,
                                         true,
                                         std::nullopt,
                                         smf::VnMember{"plant-1", n6}));
    };
    ASSERT_TRUE(rules(false).has_value());
    EXPECT_FALSE(rules(false)->from_n6);
    EXPECT_EQ(rules(false)->instance, "plant-1");
    EXPECT_EQ(rules(false)->ipv4, kAnna);
    ASSERT_TRUE(rules(true).has_value());
    EXPECT_TRUE(rules(true)->from_n6);
}

// A session without a group has nothing to do with any of this.
TEST(VnTable, AnUnknownSessionIsInNoGroup) {
    upf::vn::Table table;
    EXPECT_FALSE(table.instance_of(5, std::nullopt).has_value());
    EXPECT_FALSE(table.closed_to_n6(5));
    table.set_member_uplink(5, {1, "plant-1"});
    EXPECT_FALSE(table.instance_of(6, std::nullopt).has_value());
    EXPECT_EQ(table.instance_of(5, 1), "plant-1");
    EXPECT_FALSE(table.instance_of(5, 3).has_value()) << "a flow with a FAR of its own";
    EXPECT_TRUE(
        std::holds_alternative<Discard>(table.decide("plant-1", packet(kAnna, kBen), false)));
    table.remove_member(5);
    EXPECT_FALSE(table.instance_of(5, std::nullopt).has_value());
}
