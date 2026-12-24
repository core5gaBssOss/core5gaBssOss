// ADR-0872: which UPF serves a session (TS 23.501 6.3.3, UpfInfo of
// TS29510_Nnrf_NFManagement.yaml).
#include "../../nfs/smf/src/upf_pool.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

const json kOffice = json::parse(R"({"sst": 1, "sd": "000001"})");
const json kFactory = json::parse(R"({"sst": 2, "sd": "00000A"})");

json tai(const char* tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}

json info(const json& slice, const char* dnn) {
    return {
        {"sNssaiUpfInfoList",
         json::array({{{"sNssai", slice}, {"dnnUpfInfoList", json::array({{{"dnn", dnn}}})}}})}};
}

json profile(const char* id, const char* ip, int priority, const json& upf_info) {
    json out{{"nfInstanceId", id},
             {"nfType", "UPF"},
             {"nfStatus", "REGISTERED"},
             {"ipv4Addresses", json::array({ip})},
             {"priority", priority}};
    if (!upf_info.is_null()) {
        out["upfInfo"] = upf_info;
    }
    return out;
}

} // namespace

// ADR-0878: a UPF where traffic can leave has the DNAI in the data network's dnaiList.
TEST(SmfUpfPool, ADnaiHasToBeOneOfTheUpfs) {
    using smf::upf_serves;
    auto local = info(kOffice, "internet");
    EXPECT_FALSE(upf_serves(local, kOffice, "internet", nullptr, "site-1"));
    local["sNssaiUpfInfoList"][0]["dnnUpfInfoList"][0]["dnaiList"] = {"site-1"};
    EXPECT_TRUE(upf_serves(local, kOffice, "internet", nullptr, "site-1"));
    EXPECT_TRUE(upf_serves(local, kOffice, "internet", nullptr));
    EXPECT_FALSE(upf_serves(local, kOffice, "internet", nullptr, "site-2"));
    EXPECT_FALSE(upf_serves(nullptr, kOffice, "internet", nullptr, "site-1"));
}

TEST(SmfUpfPool, WhatAUpfInfoServes) {
    using smf::upf_serves;
    EXPECT_TRUE(upf_serves(nullptr, kOffice, "internet", tai("000001")));
    const auto factory = info(kFactory, "machines");
    EXPECT_TRUE(upf_serves(factory, json{{"sst", 2}, {"sd", "00000a"}}, "Machines", nullptr));
    EXPECT_FALSE(upf_serves(factory, kFactory, "internet", nullptr));
    EXPECT_FALSE(upf_serves(factory, kOffice, "machines", nullptr));
    EXPECT_FALSE(upf_serves(factory, json{{"sst", 2}}, "machines", nullptr))
        << "no SD is not any SD";
    EXPECT_TRUE(upf_serves(info(kOffice, "*"), kOffice, "anything", nullptr));

    json ranges{{"sst", 2}, {"sdRanges", {{{"start", "000001"}, {"end", "00000F"}}}}};
    EXPECT_TRUE(upf_serves(info(ranges, "*"), kFactory, "x", nullptr));
    EXPECT_FALSE(upf_serves(info(ranges, "*"), json{{"sst", 2}, {"sd", "000010"}}, "x", nullptr));
    EXPECT_TRUE(upf_serves(info({{"sst", 2}, {"wildcardSd", true}}, "*"), kFactory, "x", nullptr));

    auto local = factory;
    local["taiList"] = json::array({tai("00000a")});
    local["taiRangeList"] =
        json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                      {"tacRangeList", json::array({{{"start", "000100"}, {"end", "0001FF"}}})}}});
    EXPECT_TRUE(upf_serves(local, kFactory, "machines", tai("00000A")));
    EXPECT_TRUE(upf_serves(local, kFactory, "machines", tai("0001ab")));
    EXPECT_FALSE(upf_serves(local, kFactory, "machines", tai("000200")));
    auto abroad = tai("00000A");
    abroad["plmnId"]["mcc"] = "001";
    EXPECT_FALSE(upf_serves(local, kFactory, "machines", abroad));
    EXPECT_TRUE(upf_serves(local, kFactory, "machines", nullptr)) << "the AMF named no area";
}

TEST(SmfUpfPool, ChoiceByPriorityLoadAndTurn) {
    auto busy = profile("d", "10.0.0.4", 1, nullptr);
    busy["load"] = 90;
    auto gone = profile("e", "10.0.0.5", 0, nullptr);
    gone["nfStatus"] = "SUSPENDED";
    const json found{{"nfInstances",
                      {profile("a", "10.0.0.1", 5, nullptr),
                       profile("b", "10.0.0.2", 1, nullptr),
                       profile("c", "10.0.0.3", 1, nullptr),
                       busy,
                       gone,
                       profile("f", "10.0.0.6", 0, info(kFactory, "machines"))}}};
    smf::UpfPool pool;
    pool.discovered(smf::upfs_from(found));
    EXPECT_FALSE(pool.select(kOffice, "internet", nullptr).has_value()) << "none is associated";
    EXPECT_EQ(pool.without_association().size(), 5u);
    for (const auto& upf : pool.without_association()) {
        pool.associated(upf.ipv4, 1000);
    }
    const auto office = [&](const std::vector<std::string>& not_these = {}) {
        const auto upf = pool.select(kOffice, "internet", nullptr, not_these);
        return upf.has_value() ? upf->id : std::string("none");
    };
    EXPECT_EQ(pool.select(kFactory, "machines", nullptr)->ipv4, "10.0.0.6");
    EXPECT_EQ(office(), "b");
    EXPECT_EQ(office(), "c") << "equal ones take turns";
    EXPECT_EQ(office({"10.0.0.2", "10.0.0.3"}), "d");
    pool.lost("10.0.0.2");
    pool.lost("10.0.0.3");
    pool.lost("10.0.0.4");
    EXPECT_EQ(office(), "a");
    EXPECT_EQ(office({"10.0.0.1"}), "none");

    // No longer at the NRF: no new sessions, but still watched.
    pool.discovered(smf::upfs_from({{"nfInstances", {profile("b", "10.0.0.2", 1, nullptr)}}}));
    EXPECT_EQ(office(), "none") << "b has to be associated again";
    EXPECT_EQ(pool.with_association().size(), 2u);
    pool.associated("10.0.0.2", std::nullopt);
    EXPECT_EQ(office(), "b");

    EXPECT_TRUE(pool.same_run("10.0.0.2", 2000)) << "the first Recovery Time Stamp seen";
    EXPECT_TRUE(pool.same_run("10.0.0.2", 2000));
    EXPECT_FALSE(pool.same_run("10.0.0.2", 2001)) << "it started again";
    EXPECT_FALSE(pool.same_run("10.0.0.1", 1001));

    // It started again with a new ID, and the NRF still has the old profile: one UPF, not two.
    pool.discovered(smf::upfs_from(
        {{"nfInstances",
          {profile("z", "10.0.0.2", 1, nullptr), profile("b", "10.0.0.2", 1, nullptr)}}}));
    EXPECT_TRUE(pool.without_association().empty());
    EXPECT_EQ(office(), "z") << "the profile seen last is the one that is there";

    // Another address is another UPF as far as N4 goes.
    pool.discovered(smf::upfs_from({{"nfInstances", {profile("b", "10.0.0.9", 1, nullptr)}}}));
    EXPECT_EQ(office(), "none");
}

// ADR-0883: whether the classifier a session has is a way to a location too.
TEST(SmfUpfPool, AUpfIsAWayToItsOwnLocationsOnly) {
    auto local = info(kOffice, "internet");
    local["sNssaiUpfInfoList"][0]["dnnUpfInfoList"][0]["dnaiList"] = {"site-1"};
    smf::UpfPool pool;
    pool.discovered(smf::upfs_from({{"nfInstances", {profile("a", "10.0.0.1", 1, local)}}}));
    pool.associated("10.0.0.1", 1000, /*traffic_endpoints=*/true);
    EXPECT_TRUE(pool.reaches("10.0.0.1", kOffice, "internet", nullptr, "site-1"));
    EXPECT_FALSE(pool.reaches("10.0.0.1", kOffice, "internet", nullptr, "site-2"));
    EXPECT_FALSE(pool.reaches("10.0.0.2", kOffice, "internet", nullptr, "site-1"));
    EXPECT_TRUE(pool.select(kOffice, "internet", nullptr, {}, "site-1")->traffic_endpoints);
}
