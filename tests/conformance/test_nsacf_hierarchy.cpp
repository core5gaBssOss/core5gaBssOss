// ADR-0914: several NSACFs share a slice's maximum (N99, TS 23.502 4.2.11.2a and 4.2.11.4a), and a
// partner network's NSACF gets its part (N97, TS 23.502 4.2.11.5). The NSACFs here are real
// Admission objects that call each other directly; the SBI between them is in
// tests/integration/test_nsacf_hierarchy.cpp.

#include <functional>
#include <map>
#include <memory>
#include <string>

#include "../../nfs/nsacf/src/hierarchy.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using nsacf::Admission;
using nsacf::Answer;
using nsacf::Kind;
using nsacf::Operation;
using nsacf::Outcome;
using Result = Outcome::Result;

struct Node {
    nsacf::SliceAdmissionStore store;
    std::unique_ptr<Admission> admission;
    std::vector<std::string> areas;
};

class Network {
public:
    // The base URL is the instance ID here.
    Node& add(const std::string& id, json config, std::int64_t ues = 0, std::int64_t pdus = 0) {
        if (!config.contains("home_plmns")) {
            config["home_plmns"] = json::array({{{"mcc", "999"}, {"mnc", "70"}}});
        }
        auto& node = nodes_[id];
        node.store.configure("1", ues, pdus);
        const auto settings = nsacf::parse_hierarchy(config);
        node.areas = {settings.service_area};
        nsacf::Peers peers;
        peers.ask = [this, id](const std::string& url, const Operation& operation) -> Answer {
            ++asked;
            if (!nodes_.contains(url)) {
                return {};
            }
            auto theirs = operation;
            theirs.from_nsacf = id;
            if (operation.item.at("updateFlag") == "DECREASE") {
                nodes_.at(url).admission->decrease(theirs);
                return {Answer::Result::Admitted, {}};
            }
            const auto outcome = nodes_.at(url).admission->increase(theirs);
            return {outcome.result == Result::Admitted  ? Answer::Result::Admitted
                    : outcome.result == Result::Refused ? Answer::Result::Refused
                                                        : Answer::Result::UnknownSlice,
                    outcome.new_maximum};
        };
        peers.quota = [this](const std::string& url,
                             const json& snssai,
                             Kind kind,
                             const std::string& plmn) -> std::optional<std::int64_t> {
            ++asked;
            return nodes_.at(url).admission->partner_quota(
                plmn, std::to_string(snssai.at("sst").get<int>()), kind);
        };
        peers.set_maximum =
            [this](const std::string& url, const json&, Kind kind, std::int64_t max) {
                nodes_.at(url).store.set_maximum(kind, "1", max);
                return true;
            };
        peers.count = [this](const std::string& url, const json&, Kind kind) {
            auto& store = nodes_.at(url).store;
            return std::optional(kind == Kind::Ues ? store.ue_count("1") : store.pdu_count("1"));
        };
        peers.discover = [this, id] {
            std::vector<nsacf::Peers::Nsacf> out;
            for (const auto& [other, node] : nodes_) {
                if (other != id && !gone.contains(other)) {
                    out.push_back({other, other, node.areas});
                }
            }
            return std::optional(out);
        };
        node.admission = std::make_unique<Admission>(settings, node.store, peers);
        return node;
    }

    int asked = 0;
    std::set<std::string> gone;

private:
    std::map<std::string, Node> nodes_;
};

Operation ue(int number, const char* flag = "INCREASE") {
    return {.kind = Kind::Ues,
            .supi = "imsi-" + std::to_string(number),
            .an_type = "3GPP_ACCESS",
            .item = {{"updateFlag", flag}, {"snssai", {{"sst", 1}}}}};
}

Operation session(int number, const char* flag = "INCREASE") {
    auto out = ue(number, flag);
    out.kind = Kind::Pdus;
    out.pdu_session_id = 5;
    return out;
}

int admitted(Admission& admission, int from, int to, Operation (*make)(int, const char*)) {
    int count = 0;
    for (int i = from; i < to; ++i) {
        count += admission.increase(make(i, "INCREASE")).result == Result::Admitted ? 1 : 0;
    }
    return count;
}

json primary(int ues_per_request, int reserved) {
    return {{"nsac_service_area", "primary"},
            {"primary",
             {{"service_areas", {"east", "west"}},
              {"ues_per_request", ues_per_request},
              {"pdus_per_request", 3},
              {"reserved_percent", reserved},
              {"rebalance_seconds", 5}}}};
}

json local(const char* area) {
    return {{"nsac_service_area", area}, {"primary_nsacf_base_url", "p"}};
}

TEST(NsacfHierarchy, TwoAreasNeverAdmitMoreThanTheSlicesMaximumTogether) {
    Network network;
    auto& p = network.add("p", primary(4, 0), 10, 7);
    auto& east = network.add("east", local("east"));
    auto& west = network.add("west", local("west"));
    p.admission->rebalance();
    EXPECT_EQ(admitted(*east.admission, 0, 5, ue), 5);
    EXPECT_EQ(network.asked, 2) << "one question gives room for four UEs";
    EXPECT_EQ(admitted(*west.admission, 100, 120, ue), 2) << "10 less the 8 in the east's share";
    EXPECT_EQ(admitted(*east.admission, 5, 20, ue), 3);
    EXPECT_EQ(admitted(*east.admission, 0, 10, session) + admitted(*west.admission, 0, 10, session),
              7);
}

TEST(NsacfHierarchy, NoShareIsGivenBeforeThePrimaryKnowsTheSharesFromBeforeItsStart) {
    Network network;
    auto& east = network.add("east", local("east"));
    auto& west = network.add("west", local("west"));
    // What an earlier run of the primary gave.
    east.store.set_maximum(Kind::Ues, "1", 8);
    EXPECT_EQ(admitted(*east.admission, 0, 6, ue), 6);
    auto& p = network.add("p", primary(4, 0), 10, 0);
    EXPECT_EQ(admitted(*west.admission, 100, 101, ue), 0);
    p.admission->rebalance();
    EXPECT_EQ(p.store.share(Kind::Ues, "1", "east")->maximum, 6) << "its unused part is free again";
    EXPECT_EQ(east.store.maximum(Kind::Ues, "1"), 6);
    EXPECT_EQ(admitted(*west.admission, 100, 120, ue), 4);
}

TEST(NsacfHierarchy, ThePrimaryKeepsTheEntryOfAUeThatMovedWhenNoShareIsLeft) {
    Network network;
    auto& p = network.add("p", primary(5, 10), 10, 0);
    auto& east = network.add("east", local("east"));
    auto& west = network.add("west", local("west"));
    p.admission->rebalance();
    EXPECT_EQ(admitted(*east.admission, 0, 20, ue), 9) << "one of ten is kept for UEs that move";
    auto moving = ue(3);
    EXPECT_EQ(west.admission->increase(moving).result, Result::Refused);
    moving.item["ueRegInd"] = true;
    EXPECT_EQ(west.admission->increase(moving).result, Result::Admitted);
    EXPECT_TRUE(p.store.holds(Kind::Ues, "1", moving.entry()));
    EXPECT_FALSE(west.store.holds(Kind::Ues, "1", moving.entry()));
    auto leaving = ue(3, "DECREASE");
    west.admission->decrease(leaving);
    EXPECT_FALSE(p.store.holds(Kind::Ues, "1", moving.entry()));
}

TEST(NsacfHierarchy, SharesOfAnNsacfThatIsGoneAreFreeAfterThreeRounds) {
    Network network;
    auto& p = network.add("p", primary(10, 0), 10, 0);
    auto& east = network.add("east", local("east"));
    auto& west = network.add("west", local("west"));
    p.admission->rebalance();
    EXPECT_EQ(admitted(*east.admission, 0, 10, ue), 10);
    network.gone.insert("east");
    p.admission->rebalance();
    p.admission->rebalance();
    EXPECT_EQ(admitted(*west.admission, 100, 101, ue), 0);
    p.admission->rebalance();
    EXPECT_EQ(admitted(*west.admission, 100, 101, ue), 1);
}

TEST(NsacfHierarchy, WithoutAnAnswerFromThePrimaryOnlyTheOwnShareIsAdmitted) {
    Network network;
    auto& east = network.add("east", local("east"));
    east.store.set_maximum(Kind::Ues, "1", 2);
    EXPECT_EQ(admitted(*east.admission, 0, 5, ue), 2);
}

TEST(NsacfHierarchy, AnNsacfThatIsNoPrimaryGivesNoShare) {
    Network network;
    network.add("p", {{"nsac_service_area", "x"}}, 10, 10);
    auto& east = network.add("east", local("east"));
    EXPECT_EQ(admitted(*east.admission, 0, 5, ue), 0);
}

json home() {
    return {{"home_plmns", json::array({{{"mcc", "999"}, {"mnc", "71"}}})},
            {"primary", {{"ues_per_request", 2}, {"pdus_per_request", 2}, {"reserved_percent", 0}}},
            {"roaming_partners",
             json::array({{{"plmn", {{"mcc", "999"}, {"mnc", "70"}}},
                           {"slices",
                            json::array({{{"sst", 1},
                                          {"first_ues", 3},
                                          {"max_ues", 5},
                                          {"first_pdus", 1},
                                          {"max_pdus", 2}}})}}})}};
}

json visited() {
    return {
        {"roaming_partners",
         json::array({{{"plmn", {{"mcc", "999"}, {"mnc", "71"}}}, {"nsacf_base_url", "home"}}})}};
}

Operation roamer(int number, const char* mode) {
    auto out = ue(number);
    out.item["plmnId"] = {{"mcc", "999"}, {"mnc", "71"}};
    out.item["servingPlmnId"] = {{"mcc", "999"}, {"mnc", "70"}};
    out.item["nsacMode"] = mode;
    return out;
}

TEST(NsacfRoaming, TheHomeNetworksQuotaIsFetchedOnceAndIsTheLimit) {
    Network network;
    auto& h = network.add("home", home(), 100, 100);
    auto& v = network.add("visited", visited(), 50, 50);
    int count = 0;
    for (int i = 0; i < 10; ++i) {
        count += v.admission->increase(roamer(i, "VPLMN_ADMISSION")).result == Result::Admitted;
    }
    EXPECT_EQ(count, 3);
    EXPECT_EQ(network.asked, 1);
    EXPECT_EQ(h.store.available(Kind::Ues, "1"), 97) << "the home network has that much less";
    EXPECT_EQ(v.store.ue_count("1"), 0) << "roamers do not use up the visited network's own slice";
}

TEST(NsacfRoaming, WithAssistanceTheHomeNetworkRaisesTheLimitUpToTheAgreement) {
    Network network;
    network.add("home", home(), 100, 100);
    auto& v = network.add("visited", visited(), 50, 50);
    int count = 0;
    for (int i = 0; i < 10; ++i) {
        count += v.admission->increase(roamer(i, "VPLMN_WITH_HPLMN_ASSISTANCE")).result ==
                 Result::Admitted;
    }
    EXPECT_EQ(count, 5);
}

TEST(NsacfRoaming, ANetworkWithoutAnAgreementGetsNothing) {
    Network network;
    network.add("home", home(), 100, 100);
    auto& v = network.add("visited", visited(), 50, 50);
    auto stranger = roamer(1, "VPLMN_ADMISSION");
    stranger.item["plmnId"] = {{"mcc", "999"}, {"mnc", "72"}};
    EXPECT_EQ(v.admission->increase(stranger).result, Result::UnknownSlice);
}

TEST(NsacfHierarchy, SettingsThatCannotWorkAreRefused) {
    const auto with = [](json change) {
        json config{{"home_plmns", json::array({{{"mcc", "999"}, {"mnc", "70"}}})}};
        config.update(change);
        return config;
    };
    EXPECT_NO_THROW(nsacf::parse_hierarchy(with(json::object())));
    for (const auto& bad : {with({{"home_plmns", json::array()}}),
                            with({{"primary_nsacf_base_url", "https://p"},
                                  {"primary", {{"service_areas", json::array({"a"})}}}}),
                            with({{"primary", {{"ues_per_request", 0}}}}),
                            with({{"primary", {{"reserved_percent", 100}}}}),
                            with({{"primary", {{"rebalance_seconds", 1}}}})}) {
        EXPECT_THROW(nsacf::parse_hierarchy(bad), std::invalid_argument) << bad;
    }
}

} // namespace
