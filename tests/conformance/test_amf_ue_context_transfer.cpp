// ADR-0903, N14: a UE's context between two AMFs (TS 29.518 UeContext).

#include "../../nfs/amf/src/v2x.hpp"
#include "TS26510_CommonData_grp.hpp"
#include "ue_context_backup.hpp"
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

// Pc5QoSPara of TS29571_CommonData.yaml.
const json kPc5Qos{{"pc5QosFlowList",
                    {{{"pqi", 55}},
                     {{"pqi", 21},
                      {"pc5FlowBitRates", {{"guaFbr", "2000000 bps"}, {"maxFbr", "4000000 bps"}}},
                      {"range", 200}}}},
                   {"pc5LinkAmbr", "8000000 bps"}};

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
        {"smContextDnns", {{"5", "internet"}, {"6", "ims"}}},
        {"v2xContext",
         {{"nrV2xServicesAuth", {{"vehicleUeAuth", "AUTHORIZED"}}},
          {"nrUeSidelinkAmbr", "10 Mbps"}}},
        {"v2xPc5Qos", amf::pc5_qos_hex(amf::ngap::pc5_qos_from_json(kPc5Qos))}};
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
    // ADR-0998: V2X over PC5, with the PC5 QoS parameters as the YAML has them.
    EXPECT_EQ(sent.at("v2xContext").at("pc5QoSPara"), kPc5Qos);
    EXPECT_EQ(read->v2x.at("v2xContext"), known.at("v2xContext"));
    EXPECT_EQ(read->v2x.at("v2xPc5Qos"), known.at("v2xPc5Qos"));
    EXPECT_FALSE(known.at("v2xPc5Qos").get<std::string>().empty());
    EXPECT_TRUE(
        amf::ngap::pc5_qos_from_json({{"pc5QosFlowList", {{{"pqi", 1}, {"range", 60}}}}}).empty())
        << "no such Range in NGAP";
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

// ADR-0905, N18.
TEST(AmfUeContextBackup, OnlyTheKeyAndTheUesOwnRecordOpenACopy) {
    amf::UeSecurityContext context;
    context.supi = "imsi-999700000000001";
    context.kamf.fill(0x5A);
    context.downlink_count = 9;
    const amf::UeCopy copy{.guti_id = amf::ue_context_id(kOwn, 7),
                           .ue_context = amf::ue_context_for_transfer(
                               context, 17, context.downlink_count, json::object(), "")};
    aka_crypto::Aes256Key key{};
    key.fill(1);
    const auto record = amf::encode_ue_record(key, copy, "amf-1", std::chrono::system_clock::now());
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->body.find("5a5a5a"), std::string::npos) << "the KAMF in clear";

    const auto read = amf::read_ue_record(key, record->content_type_header, record->body);
    ASSERT_TRUE(read.has_value()) << read.error();
    EXPECT_EQ(read->security.kamf, context.kamf);
    EXPECT_EQ(read->security.uplink_count, 17U);
    EXPECT_GT(read->security.downlink_count, 9U) << "never a COUNT the UE has seen";

    auto wrong = key;
    wrong[0] = 2;
    EXPECT_FALSE(amf::read_ue_record(wrong, record->content_type_header, record->body).has_value());
    auto moved = record->body;
    moved.replace(moved.find("000000001"), 9, "000000002");
    EXPECT_FALSE(amf::read_ue_record(key, record->content_type_header, moved).has_value());
}

TEST(AmfUeContextBackup, SettingsAreChecked) {
    EXPECT_FALSE(amf::parse_context_backup(json::object())->enabled);
    json on{{"enabled", true}, {"udsf_base_url", "https://udsf:7830"}, {"realm_id", "r"}};
    EXPECT_FALSE(amf::parse_context_backup(on).has_value()) << "no storage and no key";
    on["storage_id"] = "s";
    on["kek_file"] = "k";
    EXPECT_TRUE(amf::parse_context_backup(on).has_value());
    on["ttl_seconds"] = 5;
    EXPECT_FALSE(amf::parse_context_backup(on).has_value());
}

} // namespace
