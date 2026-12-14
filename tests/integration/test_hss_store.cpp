// HSS store and vector generation (ADR-0796), without processes. Vectors are checked against the
// published TS 35.207 V19 Test Set 1 outputs (K 465b5ce8..., RAND 23553cbe..., SQN ff9bb4d0b607,
// AMF b9b9: OPc cd63cb71..., MAC-A 4a9ffac354dfafb3, RES a54211d5e3ba50bf, AK aa689c648370), so
// a wrong AUTN layout or a wrong key in use fails here.
#include <nlohmann/json.hpp>

#include "aka_crypto/hex.hpp"
#include "av.hpp"
#include "hss_store.hpp"

#include <gtest/gtest.h>

namespace {
using nlohmann::json;

json test_set_1(const std::string& imsi) {
    return json{{"imsi", imsi},
                {"k", "465b5ce8b199b49faa5f0a2ee238a6bc"},
                {"op", "cdc202d5123e20f62b6d676ac72cb318"},
                {"amf", "b9b9"},
                {"sqn", "ff9bb4d0b607"}};
}

hss::SubscriberStore store_with(json sub) {
    return hss::SubscriberStore({*hss::parse_subscriber(sub)});
}

TEST(HssStore, ParsesOpIntoOpc) {
    const auto s = hss::parse_subscriber(test_set_1("999700000000101"));
    ASSERT_TRUE(s) << s.error();
    EXPECT_EQ(aka_crypto::to_hex(s->opc), "cd63cb71954a9f4e48a5994e37a02baf");
}

TEST(HssStore, RejectsMalformedSubscribers) {
    auto bad = test_set_1("12");
    EXPECT_FALSE(hss::parse_subscriber(bad));
    bad = test_set_1("999700000000101");
    bad["k"] = "00";
    EXPECT_FALSE(hss::parse_subscriber(bad));
    bad = test_set_1("999700000000101");
    bad.erase("op");
    EXPECT_FALSE(hss::parse_subscriber(bad));
}

TEST(HssAv, FiveGHeAkaMatchesTestSet1) {
    auto store = store_with(test_set_1("999700000000101"));
    const auto m = store.next_av_material("999700000000101");
    ASSERT_TRUE(m);
    const auto rand = *aka_crypto::from_hex<16>("23553cbe9637a89d218ae64dae47bf35");
    const auto av =
        hss::generate_av(*m, hss::AvKind::FiveGHeAka, "5G:mnc070.mcc999.3gppnetwork.org", rand);
    ASSERT_TRUE(av.av5GHeAka);
    EXPECT_FALSE(av.avEapAkaPrime);
    // AUTN = (SQN xor AK) || AMF || MAC-A = (ff9bb4d0b607 xor aa689c648370) || b9b9 || MAC-A.
    EXPECT_EQ(av.av5GHeAka->autn, "55f328b43577b9b94a9ffac354dfafb3");
    EXPECT_EQ(av.av5GHeAka->rand, "23553cbe9637a89d218ae64dae47bf35");
}

TEST(HssAv, EapAkaPrimeCarriesResAsXres) {
    auto store = store_with(test_set_1("999700000000101"));
    const auto m = store.next_av_material("999700000000101");
    const auto rand = *aka_crypto::from_hex<16>("23553cbe9637a89d218ae64dae47bf35");
    const auto av =
        hss::generate_av(*m, hss::AvKind::EapAkaPrime, "5G:mnc070.mcc999.3gppnetwork.org", rand);
    ASSERT_TRUE(av.avEapAkaPrime);
    EXPECT_EQ(av.avEapAkaPrime->xres, "a54211d5e3ba50bf");
    EXPECT_EQ(av.avEapAkaPrime->autn, "55f328b43577b9b94a9ffac354dfafb3");
}

TEST(HssStore, EachVectorAdvancesTheSqn) {
    auto store = store_with(test_set_1("999700000000101"));
    EXPECT_EQ(aka_crypto::to_hex(store.next_av_material("999700000000101")->sqn), "ff9bb4d0b607");
    EXPECT_EQ(aka_crypto::to_hex(store.next_av_material("999700000000101")->sqn), "ff9bb4d0b608");
    EXPECT_FALSE(store.next_av_material("999700000000199"));
}

TEST(HssStore, ResynchronisesOnAGenuineAutsOnly) {
    auto store = store_with(test_set_1("999700000000101"));
    const auto s = *hss::parse_subscriber(test_set_1("999700000000101"));
    const auto rand = *aka_crypto::from_hex<16>("23553cbe9637a89d218ae64dae47bf35");
    // The UE's AUTS for SQN_MS 000000001000 (TS 33.102 6.3.3): (SQN_MS xor AK*) || MAC-S.
    const aka_crypto::Sqn sqn_ms{0, 0, 0, 0, 0x10, 0};
    const auto ak_star = aka_crypto::f5_star(s.opc, s.k, rand);
    const auto mac_s = aka_crypto::f1_star(s.opc, s.k, rand, sqn_ms);
    aka_crypto::Auts auts{};
    for (std::size_t i = 0; i < 6; ++i) {
        auts[i] = sqn_ms[i] ^ ak_star[i];
    }
    std::copy(mac_s.begin(), mac_s.end(), auts.begin() + 6);

    auto tampered = auts;
    tampered[13] ^= 1;
    EXPECT_EQ(store.resynchronise("999700000000101", rand, tampered), std::optional<bool>(false));
    EXPECT_EQ(aka_crypto::to_hex(store.next_av_material("999700000000101")->sqn), "ff9bb4d0b607");

    EXPECT_EQ(store.resynchronise("999700000000101", rand, auts), std::optional<bool>(true));
    // SQN_MS + 2^16 (ADR-0037).
    EXPECT_EQ(aka_crypto::to_hex(store.next_av_material("999700000000101")->sqn), "000000011000");
    EXPECT_EQ(store.resynchronise("999700000000199", rand, auts), std::nullopt);
}

// TS 29.563 5.4.2.2.2 step 1: which registrations each deregistration reason deletes.
TEST(HssStore, DeregistrationReasonsCancelTheNodesTheTableNames) {
    const auto with_all = [] {
        auto j = test_set_1("999700000000101");
        j["servingNodes"] = {{"mme", true}, {"sgsn", true}, {"mscVlr", true}};
        return store_with(j);
    };
    {
        auto s = with_all();
        const auto c = *s.deregister_serving_nodes("999700000000101", "EPS_TO_5GS_MOBILITY");
        EXPECT_TRUE(c.mme && c.sgsn && c.msc_vlr);
        const auto left = *s.serving_nodes("999700000000101");
        EXPECT_FALSE(left.mme || left.sgsn || left.msc_vlr);
    }
    {
        auto s = with_all();
        const auto c =
            *s.deregister_serving_nodes("999700000000101", "EPS_TO_5GS_MOBILITY_WITHOUT_N26_IWK");
        EXPECT_FALSE(c.mme);
        EXPECT_TRUE(c.sgsn);
        EXPECT_FALSE(c.msc_vlr);
        EXPECT_TRUE(s.serving_nodes("999700000000101")->mme);
    }
    {
        auto s = with_all();
        const auto c =
            *s.deregister_serving_nodes("999700000000101", "UE_INITIAL_AND_DUAL_REGISTRATION");
        EXPECT_FALSE(c.mme || c.msc_vlr);
        EXPECT_TRUE(c.sgsn);
    }
    {
        auto s = with_all();
        const auto c =
            *s.deregister_serving_nodes("999700000000101", "UE_INITIAL_AND_SINGLE_REGISTRATION");
        EXPECT_TRUE(c.mme && c.sgsn && c.msc_vlr);
    }
    auto s = store_with(test_set_1("999700000000101"));
    const auto none = *s.deregister_serving_nodes("999700000000101", "EPS_TO_5GS_MOBILITY");
    EXPECT_FALSE(none.mme || none.sgsn || none.msc_vlr) << "not registered in EPS: still 204";
    EXPECT_FALSE(s.deregister_serving_nodes("999700000000199", "EPS_TO_5GS_MOBILITY"));
}

TEST(HssStore, ImeiUpdateReturnsThePreviousIdentity) {
    auto s = store_with(test_set_1("999700000000101"));
    auto prev = s.update_imei("999700000000101", std::string("35100000000002"), std::nullopt);
    ASSERT_TRUE(prev);
    EXPECT_FALSE(*prev) << "nothing stored before";
    prev = s.update_imei("999700000000101", std::nullopt, std::string("3510000000000301"));
    ASSERT_TRUE(prev && *prev);
    EXPECT_EQ((*prev)->first, std::optional<std::string>("35100000000002"));
    EXPECT_FALSE((*prev)->second);
    EXPECT_FALSE(s.update_imei("999700000000199", std::string("35100000000002"), std::nullopt));
}

TEST(HssStore, StoresAreBounded) {
    hss::PpDataStore pp({.max_entries = 1, .max_per_consumer = 1});
    auto put = pp.put("c", "anyUE", "af-1", json{{"referenceId", 1}});
    ASSERT_TRUE(put);
    EXPECT_TRUE(*put) << "created";
    put = pp.put("c", "anyUE", "af-1", json{{"referenceId", 2}});
    ASSERT_TRUE(put);
    EXPECT_FALSE(*put) << "replaced";
    EXPECT_FALSE(pp.put("c", "anyUE", "af-2", json{{"referenceId", 1}}));
    EXPECT_TRUE(pp.remove("anyUE", "af-1"));
    EXPECT_TRUE(pp.put("c", "anyUE", "af-2", json{{"referenceId", 1}}));

    hss::SubscriptionStore subs({.max_entries = 1, .max_per_consumer = 1});
    const auto id = subs.create("c", {"999700000000101", json::object()});
    ASSERT_TRUE(id);
    EXPECT_FALSE(subs.create("c", {"999700000000101", json::object()}));
    EXPECT_FALSE(subs.get("999700000000102", *id)) << "a subscription belongs to its ueId";
    EXPECT_TRUE(subs.remove("999700000000101", *id));
}

} // namespace
