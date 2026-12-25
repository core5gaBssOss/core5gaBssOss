// ADR-0903, N14: a UE's context between two AMFs (TS 29.518 UeContext).

#include "TS26510_CommonData_grp.hpp"
#include "ue_context_transfer.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

const amf::Guami kOwn{"999", "70", 0xAB, 0x3FF, 0x3F};

TEST(AmfUeContextTransfer, TheUeIsNamedByItsGuti) {
    const auto id = amf::ue_context_id(kOwn, 0x0000C0DE);
    EXPECT_EQ(id, "5g-guti-99970abffff0000c0de");
    EXPECT_EQ(amf::tmsi_of(id, kOwn), 0xC0DEU);
    EXPECT_EQ(amf::tmsi_of("5g-guti-99970ABFFFF0000C0DE", kOwn), 0xC0DEU);
    auto other = kOwn;
    other.set_id = 1;
    EXPECT_FALSE(amf::tmsi_of(id, other).has_value());
    EXPECT_FALSE(amf::tmsi_of("imsi-999700000000001", kOwn).has_value());
    EXPECT_FALSE(amf::tmsi_of("5g-guti-", kOwn).has_value());
}

TEST(AmfUeContextTransfer, WhatOneAmfWritesTheOtherReads) {
    amf::UeSecurityContext context;
    context.supi = "imsi-999700000000001";
    context.kamf.fill(0x5A);
    context.ngksi = 3;
    context.ue_security_capability = {0xE0, 0xE0};
    context.nas_algorithms = {.ciphering = 1, .integrity = 2};
    context.allowed_nssai = {{.sst = 1, .sd = std::array<std::uint8_t, 3>{0, 0, 1}},
                             {.sst = 2, .sd = {}}};
    context.pei = "imei-004999010640000";
    const json known{
        {"smContextRefs", {{"5", "ref-5"}, {"6", "https://smf2/x/ref-6"}, {"7", "ref-7"}}},
        {"smContextSnssais", {{"5", {{"sst", 1}}}, {"6", {{"sst", 2}}}}},
        {"smContextDnns", {{"5", "internet"}, {"6", "ims"}}}};
    const auto sent =
        amf::ue_context_for_transfer(context, 17, 9, known, "https://smf/sm-contexts");
    EXPECT_NO_THROW((void)sent.get<sbi_gen::UeContext>()); // has what the YAML requires

    const auto read = amf::read_transferred_ue(sent);
    ASSERT_TRUE(read.has_value()) << read.error();
    EXPECT_EQ(read->security.supi, context.supi);
    EXPECT_EQ(read->security.kamf, context.kamf);
    EXPECT_EQ(read->security.ngksi, 3);
    EXPECT_EQ(read->security.uplink_count, 17U);
    EXPECT_EQ(read->security.downlink_count, 9U);
    EXPECT_EQ(read->security.ue_security_capability, context.ue_security_capability);
    EXPECT_EQ(read->security.nas_algorithms.ciphering, 1);
    EXPECT_EQ(read->security.nas_algorithms.integrity, 2);
    EXPECT_EQ(read->security.allowed_nssai, context.allowed_nssai);
    EXPECT_EQ(read->security.pei, context.pei);
    // Session 7 has no known slice; a reference becomes a URI that works at the other AMF.
    EXPECT_EQ(read->sessions.at("smContextRefs"),
              (json{{"5", "https://smf/sm-contexts/ref-5"}, {"6", "https://smf2/x/ref-6"}}));
    EXPECT_EQ(read->sessions.at("smContextDnns").at("6"), "ims");
}

TEST(AmfUeContextTransfer, AContextThatCannotBeUsedIsRefused) {
    amf::UeSecurityContext context;
    context.supi = "imsi-999700000000001";
    const auto good = amf::ue_context_for_transfer(context, 0, 0, json::object(), "");
    ASSERT_TRUE(amf::read_transferred_ue(good).has_value());
    auto derived = good;
    derived["seafData"]["keyAmfHDerivationInd"] = true;
    EXPECT_FALSE(amf::read_transferred_ue(derived).has_value());
    auto null_integrity = good;
    null_integrity["mmContextList"][0]["nasSecurityMode"]["integrityAlgorithm"] = "NIA0";
    EXPECT_FALSE(amf::read_transferred_ue(null_integrity).has_value());
    auto only_supi = json{{"supi", "imsi-1"}};
    EXPECT_FALSE(amf::read_transferred_ue(only_supi).has_value());
}

} // namespace
