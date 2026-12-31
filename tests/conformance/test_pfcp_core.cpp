// Unit tests for libs/pfcp-core -- byte layouts confirmed against the real 3GPP TS 29.244 V14.3.0
// spec PDF (see pfcp_core/header.hpp's own comment for the version-gap disclosure and
// docs/DECISIONS.md ADR-0039).

#include <nlohmann/json.hpp>

#include <optional>

#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/pfcp_json.hpp"
#include "pfcp_core/pfd_ies.hpp"
#include "pfcp_core/session_ies.hpp"

#include <gtest/gtest.h>

TEST(PfcpHeader, EncodesNodeRelatedHeaderWithCorrectByteLayout) {
    pfcp_core::Header h;
    h.has_seid = false;
    h.message_type = pfcp_core::MessageType::HeartbeatRequest;
    h.sequence_number = 0x010203;

    const auto bytes = pfcp_core::encode_header(h, /*ies_length=*/5);
    // version=1(001) in bits 8-6, spare=000, MP=0, S=0 -> octet1 = 0b00100000 = 0x20
    ASSERT_EQ(bytes.size(), 8u);
    EXPECT_EQ(bytes[0], 0x20);
    EXPECT_EQ(bytes[1], static_cast<std::uint8_t>(pfcp_core::MessageType::HeartbeatRequest));
    // message_length = overhead(4) + ies_length(5) = 9
    EXPECT_EQ(bytes[2], 0x00);
    EXPECT_EQ(bytes[3], 0x09);
    EXPECT_EQ(bytes[4], 0x01);
    EXPECT_EQ(bytes[5], 0x02);
    EXPECT_EQ(bytes[6], 0x03);
    EXPECT_EQ(bytes[7], 0x00); // spare
}

TEST(PfcpHeader, NodeRelatedHeaderRoundTrips) {
    pfcp_core::Header h;
    h.has_seid = false;
    h.message_type = pfcp_core::MessageType::AssociationSetupResponse;
    h.sequence_number = 0xABCDEF;

    auto bytes = pfcp_core::encode_header(h, /*ies_length=*/20);
    bytes.resize(bytes.size() + 20); // simulate trailing IE bytes

    std::size_t offset = 0;
    std::uint16_t ies_length = 0;
    const auto decoded = pfcp_core::decode_header(bytes, offset, ies_length);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_FALSE(decoded->has_seid);
    EXPECT_EQ(decoded->message_type, pfcp_core::MessageType::AssociationSetupResponse);
    EXPECT_EQ(decoded->sequence_number, 0xABCDEFu);
    EXPECT_EQ(offset, 8u);
    EXPECT_EQ(ies_length, 20u);
}

TEST(PfcpHeader, SessionRelatedHeaderRoundTrips) {
    pfcp_core::Header h;
    h.has_seid = true;
    h.seid = 0x0123456789ABCDEFULL;
    h.message_type = pfcp_core::MessageType::SessionEstablishmentRequest;
    h.sequence_number = 42;

    auto bytes = pfcp_core::encode_header(h, /*ies_length=*/7);
    ASSERT_EQ(bytes.size(), 16u);
    bytes.resize(bytes.size() + 7);

    std::size_t offset = 0;
    std::uint16_t ies_length = 0;
    const auto decoded = pfcp_core::decode_header(bytes, offset, ies_length);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(decoded->has_seid);
    EXPECT_EQ(decoded->seid, 0x0123456789ABCDEFULL);
    EXPECT_EQ(decoded->sequence_number, 42u);
    EXPECT_EQ(offset, 16u);
    EXPECT_EQ(ies_length, 7u);
}

TEST(PfcpHeader, RejectsTooShortBuffer) {
    std::vector<std::uint8_t> bytes = {0x20, 0x01, 0x00};
    std::size_t offset = 0;
    std::uint16_t ies_length = 0;
    EXPECT_FALSE(pfcp_core::decode_header(bytes, offset, ies_length).has_value());
}

TEST(PfcpHeader, RejectsUnrecognizedVersion) {
    std::vector<std::uint8_t> bytes = {0x40, 0x01, 0x00, 0x04, 0, 0, 0, 0}; // version=2
    std::size_t offset = 0;
    std::uint16_t ies_length = 0;
    EXPECT_FALSE(pfcp_core::decode_header(bytes, offset, ies_length).has_value());
}

TEST(PfcpIe, EncodeDecodeRoundTrips) {
    std::vector<std::uint8_t> out;
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(pfcp_core::IeType::Cause), {0x01});
    pfcp_core::encode_ie(
        out, static_cast<std::uint16_t>(pfcp_core::IeType::NodeId), {0x00, 10, 0, 0, 1});

    const auto ies = pfcp_core::decode_ies(out);
    ASSERT_TRUE(ies.has_value());
    ASSERT_EQ(ies->size(), 2u);
    EXPECT_EQ((*ies)[0].type, static_cast<std::uint16_t>(pfcp_core::IeType::Cause));
    EXPECT_EQ((*ies)[0].value, (std::vector<std::uint8_t>{0x01}));
    EXPECT_EQ((*ies)[1].type, static_cast<std::uint16_t>(pfcp_core::IeType::NodeId));

    const auto* cause_ie =
        pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::Cause));
    ASSERT_NE(cause_ie, nullptr);
    EXPECT_EQ(cause_ie->value, (std::vector<std::uint8_t>{0x01}));
    EXPECT_EQ(pfcp_core::find_ie(*ies, 9999), nullptr);
}

TEST(PfcpIe, DecodeRejectsTruncatedIe) {
    const std::vector<std::uint8_t> bytes = {
        0x00, 19, 0x00, 0x05, 0x01}; // declares length 5, has 1
    EXPECT_FALSE(pfcp_core::decode_ies(bytes).has_value());
}

TEST(PfcpCommonIes, CauseRoundTrips) {
    const auto bytes = pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted);
    EXPECT_EQ(bytes, (std::vector<std::uint8_t>{0x01}));
    const auto decoded = pfcp_core::decode_cause(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, pfcp_core::Cause::RequestAccepted);
}

TEST(PfcpCommonIes, CauseSessionContextNotFoundRoundTrips) {
    // ADR-0071: real Table 8.2.1-1 value 65, added for Session Deletion's unknown-SEID case.
    const auto bytes = pfcp_core::encode_cause(pfcp_core::Cause::SessionContextNotFound);
    EXPECT_EQ(bytes, (std::vector<std::uint8_t>{65}));
    const auto decoded = pfcp_core::decode_cause(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, pfcp_core::Cause::SessionContextNotFound);
}

TEST(PfcpCommonIes, RecoveryTimeStampRoundTrips) {
    const std::time_t now = 1754660000; // arbitrary fixed Unix time
    const auto bytes = pfcp_core::encode_recovery_time_stamp(now);
    ASSERT_EQ(bytes.size(), 4u);
    const auto decoded = pfcp_core::decode_recovery_time_stamp(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, now);
}

TEST(PfcpCommonIes, NodeIdIpv4RoundTrips) {
    const std::array<std::uint8_t, 4> ip{127, 0, 0, 5};
    const auto bytes = pfcp_core::encode_node_id_ipv4(ip);
    EXPECT_EQ(bytes, (std::vector<std::uint8_t>{0x00, 127, 0, 0, 5}));
    const auto decoded = pfcp_core::decode_node_id_ipv4(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, ip);
}

TEST(PfcpCommonIes, NodeIdIpv4RejectsWrongType) {
    const std::vector<std::uint8_t> bytes = {0x02, 127, 0, 0, 5}; // type=2 (FQDN), not IPv4
    EXPECT_FALSE(pfcp_core::decode_node_id_ipv4(bytes).has_value());
}

TEST(PfcpCommonIes, FunctionFeaturesNoneAreCorrectLength) {
    EXPECT_EQ(pfcp_core::encode_up_function_features_none().size(), 2u);
    EXPECT_EQ(pfcp_core::encode_cp_function_features_none().size(), 1u);
}

TEST(PfcpSessionIes, SourceAndDestinationInterfaceRoundTrip) {
    const auto src = pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Access);
    EXPECT_EQ(src, (std::vector<std::uint8_t>{0x00}));
    const auto dst = pfcp_core::encode_destination_interface(pfcp_core::InterfaceValue::Core);
    EXPECT_EQ(dst, (std::vector<std::uint8_t>{0x01}));
    EXPECT_EQ(pfcp_core::decode_interface_value(src), pfcp_core::InterfaceValue::Access);
    EXPECT_EQ(pfcp_core::decode_interface_value(dst), pfcp_core::InterfaceValue::Core);
}

TEST(PfcpSessionIes, PdrIdRoundTrips) {
    const auto bytes = pfcp_core::encode_pdr_id(1);
    EXPECT_EQ(bytes, (std::vector<std::uint8_t>{0x00, 0x01}));
    EXPECT_EQ(pfcp_core::decode_pdr_id(bytes), 1u);
}

TEST(PfcpSessionIes, PrecedenceRoundTrips) {
    const auto bytes = pfcp_core::encode_precedence(100);
    const auto decoded = pfcp_core::decode_precedence(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, 100u);
}

TEST(PfcpSessionIes, FarIdRoundTrips) {
    const auto bytes = pfcp_core::encode_far_id(1);
    const auto decoded = pfcp_core::decode_far_id(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, 1u);
}

TEST(PfcpSessionIes, ApplyActionForwardIsDetected) {
    const auto bytes = pfcp_core::encode_apply_action_forward();
    EXPECT_TRUE(pfcp_core::decode_apply_action_has_forward(bytes));
    EXPECT_FALSE(pfcp_core::decode_apply_action_has_forward({0x00})); // DROP only
}

TEST(PfcpSessionIes, FTeidChooseRequestRoundTrips) {
    const auto bytes = pfcp_core::encode_f_teid_choose_ipv4();
    EXPECT_EQ(bytes, (std::vector<std::uint8_t>{0x05})); // V4|CH
    EXPECT_TRUE(pfcp_core::decode_f_teid_is_choose_request(bytes));
}

TEST(PfcpSessionIes, FTeidAllocatedRoundTrips) {
    const std::array<std::uint8_t, 4> ip{10, 0, 0, 5};
    const auto bytes = pfcp_core::encode_f_teid_allocated_ipv4(0x12345678, ip);
    ASSERT_EQ(bytes.size(), 9u);
    EXPECT_FALSE(pfcp_core::decode_f_teid_is_choose_request(bytes));
    const auto decoded = pfcp_core::decode_f_teid_allocated_ipv4(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->teid, 0x12345678u);
    EXPECT_EQ(decoded->ipv4, ip);
}

TEST(PfcpSessionIes, FTeidAllocatedRejectsChooseFlagSet) {
    const auto choose_bytes = pfcp_core::encode_f_teid_choose_ipv4();
    EXPECT_FALSE(pfcp_core::decode_f_teid_allocated_ipv4(choose_bytes).has_value());
}

TEST(PfcpSessionIes, FSeidRoundTrips) {
    pfcp_core::FSeid seid;
    seid.seid = 0x0123456789ABCDEFULL;
    seid.ipv4 = {127, 0, 0, 1};
    const auto bytes = pfcp_core::encode_f_seid_ipv4(seid);
    ASSERT_EQ(bytes.size(), 13u);
    const auto decoded = pfcp_core::decode_f_seid_ipv4(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->seid, seid.seid);
    EXPECT_EQ(decoded->ipv4, seid.ipv4);
}

TEST(PfcpSessionIes, GroupedIeRoundTripsViaExistingIeCodec) {
    // Create PDR (grouped): PDR ID + Precedence + PDI(grouped: Source Interface) + FAR ID --
    // confirms encode_ie/decode_ies (built for flat IEs) work unmodified for grouped IEs too, per
    // TS 29.244 §7.2.3.3's own statement that a grouped IE's value is just concatenated child IEs.
    std::vector<std::uint8_t> pdi;
    pfcp_core::encode_ie(pdi,
                         static_cast<std::uint16_t>(pfcp_core::IeType::SourceInterface),
                         pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Access));

    std::vector<std::uint8_t> pdr;
    pfcp_core::encode_ie(
        pdr, static_cast<std::uint16_t>(pfcp_core::IeType::PdrId), pfcp_core::encode_pdr_id(1));
    pfcp_core::encode_ie(pdr,
                         static_cast<std::uint16_t>(pfcp_core::IeType::Precedence),
                         pfcp_core::encode_precedence(100));
    pfcp_core::encode_ie(pdr, static_cast<std::uint16_t>(pfcp_core::IeType::Pdi), pdi);
    pfcp_core::encode_ie(
        pdr, static_cast<std::uint16_t>(pfcp_core::IeType::FarId), pfcp_core::encode_far_id(1));

    const auto pdr_ies = pfcp_core::decode_ies(pdr);
    ASSERT_TRUE(pdr_ies.has_value());
    ASSERT_EQ(pdr_ies->size(), 4u);

    const auto* pdi_ie =
        pfcp_core::find_ie(*pdr_ies, static_cast<std::uint16_t>(pfcp_core::IeType::Pdi));
    ASSERT_NE(pdi_ie, nullptr);
    const auto pdi_ies = pfcp_core::decode_ies(pdi_ie->value);
    ASSERT_TRUE(pdi_ies.has_value());
    ASSERT_EQ(pdi_ies->size(), 1u);
    const auto* src_if_ie = pfcp_core::find_ie(
        *pdi_ies, static_cast<std::uint16_t>(pfcp_core::IeType::SourceInterface));
    ASSERT_NE(src_if_ie, nullptr);
    EXPECT_EQ(pfcp_core::decode_interface_value(src_if_ie->value),
              pfcp_core::InterfaceValue::Access);
}

TEST(PfcpSessionIes, UrrIdRoundTrips) {
    const auto bytes = pfcp_core::encode_urr_id(1);
    ASSERT_EQ(bytes.size(), 4u);
    EXPECT_EQ(bytes, (std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01}));
    EXPECT_EQ(pfcp_core::decode_urr_id(bytes), 1u);
}

TEST(PfcpSessionIes, UrSeqnRoundTrips) {
    const auto bytes = pfcp_core::encode_ur_seqn(42);
    ASSERT_EQ(bytes.size(), 4u);
    EXPECT_EQ(pfcp_core::decode_ur_seqn(bytes), 42u);
}

TEST(PfcpSessionIes, MeasurementMethodVolumeSetsVolumBit) {
    const auto bytes = pfcp_core::encode_measurement_method_volume();
    ASSERT_EQ(bytes.size(), 1u);
    EXPECT_EQ(bytes[0] & 0x02, 0x02); // bit 2 - VOLUM, TS 29.244 Figure 8.2.40-1
}

TEST(PfcpSessionIes, ReportingTriggersVolumeSetsVolthAndVolqu) {
    const auto bytes = pfcp_core::encode_reporting_triggers_volume();
    ASSERT_EQ(bytes.size(), 2u);
    EXPECT_EQ(bytes[0] & 0x02, 0x02); // octet 5 bit 2 - VOLTH
    EXPECT_EQ(bytes[1] & 0x01, 0x01); // octet 6 bit 1 - VOLQU
}

TEST(PfcpSessionIes, VolumeTotalRoundTrips) {
    // TS 29.244 Figure 8.2.13-1 (Volume Threshold) / 8.2.50-1 (Volume Quota) / 8.2.44-1 (Volume
    // Measurement): all three share this exact TOVOL-flag + Unsigned64 layout.
    const auto bytes = pfcp_core::encode_volume_total(10'000'000'000ULL); // 10 GB, decimal
    ASSERT_EQ(bytes.size(), 9u);
    EXPECT_EQ(bytes[0] & 0x01, 0x01); // TOVOL bit
    EXPECT_EQ(pfcp_core::decode_volume_total(bytes), 10'000'000'000ULL);
}

TEST(PfcpSessionIes, VolumeTotalDecodeRejectsMissingTovolBit) {
    std::vector<std::uint8_t> bytes(9, 0); // flag octet 0 -- no TOVOL bit set
    EXPECT_FALSE(pfcp_core::decode_volume_total(bytes).has_value());
}

TEST(PfcpSessionIes, VolumeMeasurementCarriesTotalUplinkAndDownlink) {
    // TS 29.244 V19.6.0 5.2.2.2 (all three counters) and Figure 8.2.44-1: flags TOVOL (bit 1),
    // ULVOL (bit 2), DLVOL (bit 3), then Total, Uplink and Downlink Volume as Unsigned64.
    const auto bytes = pfcp_core::encode_volume_measurement(0x0102030405060708ULL, 0x10, 0x0200);
    ASSERT_EQ(bytes.size(), 25u);
    EXPECT_EQ(bytes[0], 0x07);
    const std::vector<std::uint8_t> total(bytes.begin() + 1, bytes.begin() + 9);
    EXPECT_EQ(total, (std::vector<std::uint8_t>{1, 2, 3, 4, 5, 6, 7, 8}));
    EXPECT_EQ(bytes[16], 0x10); // Uplink Volume, last octet
    EXPECT_EQ(bytes[23], 0x02); // Downlink Volume, octets 7-8 of the field
    EXPECT_EQ(bytes[24], 0x00);
}

TEST(PfcpSessionIes, VolumeTotalDecodesFromAMeasurementWithAllCounters) {
    // The SMF reads the Total Volume out of the UPF's Volume Measurement; the Uplink and Downlink
    // fields after it must not make the decode fail.
    EXPECT_EQ(pfcp_core::decode_volume_total(pfcp_core::encode_volume_measurement(300, 100, 200)),
              300u);
    std::vector<std::uint8_t> truncated = {0x07, 0, 0, 0, 0, 0, 0, 1};
    EXPECT_FALSE(pfcp_core::decode_volume_total(truncated).has_value());
}

TEST(PfcpSessionIes, ReportTypeDetectsUsageReportBit) {
    EXPECT_TRUE(pfcp_core::decode_report_type_has_usage_report({0x02}));  // bit 2 - USAR
    EXPECT_FALSE(pfcp_core::decode_report_type_has_usage_report({0x01})); // bit 1 - DLDR only
}

TEST(PfcpSessionIes, EncodeReportTypeUsageReportRoundTrips) {
    EXPECT_TRUE(pfcp_core::decode_report_type_has_usage_report(
        pfcp_core::encode_report_type_usage_report()));
}

TEST(PfcpSessionIes, UsageReportTriggerDecodesVolumeThreshold) {
    EXPECT_EQ(pfcp_core::decode_usage_report_trigger({0x02, 0x00}),
              pfcp_core::UsageReportTriggerValue::VolumeThreshold);
}

TEST(PfcpSessionIes, UsageReportTriggerDecodesVolumeQuotaExhausted) {
    EXPECT_EQ(pfcp_core::decode_usage_report_trigger({0x00, 0x01}),
              pfcp_core::UsageReportTriggerValue::VolumeQuotaExhausted);
}

TEST(PfcpSessionIes, UsageReportTriggerDecodesOtherForUnrecognizedBits) {
    EXPECT_EQ(pfcp_core::decode_usage_report_trigger({0x01, 0x00}), // PERIO only
              pfcp_core::UsageReportTriggerValue::Other);
}

TEST(PfcpSessionIes, EncodeUsageReportTriggerVolthRoundTrips) {
    EXPECT_EQ(
        pfcp_core::decode_usage_report_trigger(pfcp_core::encode_usage_report_trigger_volth()),
        pfcp_core::UsageReportTriggerValue::VolumeThreshold);
}

TEST(PfcpSessionIes, EncodeUsageReportTriggerVolquRoundTrips) {
    EXPECT_EQ(
        pfcp_core::decode_usage_report_trigger(pfcp_core::encode_usage_report_trigger_volqu()),
        pfcp_core::UsageReportTriggerValue::VolumeQuotaExhausted);
}

TEST(PfcpSessionIes, EncodeUsageReportTriggerTermrSetsOctet6Bit4) {
    // TS 29.244 §8.2.41 octet 6 bit 4 = TERMR = 0x08 -- decode_usage_report_trigger has no
    // TERMR-specific enum value (this project's disclosed narrow scope, see its own header
    // comment), so this checks the real wire bytes directly rather than round-tripping through it.
    EXPECT_EQ(pfcp_core::encode_usage_report_trigger_termr(),
              (std::vector<std::uint8_t>{0x00, 0x08}));
}

// --- ADR-0071 (gap-closure Tier 1d): QER ID, BAR ID, Gate Status, MBR ---

TEST(PfcpSessionIes, QerIdRoundTrips) {
    const auto encoded = pfcp_core::encode_qer_id(42);
    EXPECT_EQ(encoded.size(), 4u);
    const auto decoded = pfcp_core::decode_qer_id(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, 42u);
}

TEST(PfcpSessionIes, BarIdRoundTripsAsSingleOctet) {
    const auto encoded = pfcp_core::encode_bar_id(7);
    EXPECT_EQ(encoded.size(), 1u); // real, confirmed: 1 octet, not 4 like QER/FAR/URR ID
    const auto decoded = pfcp_core::decode_bar_id(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, 7u);
}

TEST(PfcpSessionIes, GateStatusBothOpenRoundTrips) {
    pfcp_core::GateStatus gs;
    gs.ul_closed = false;
    gs.dl_closed = false;
    const auto encoded = pfcp_core::encode_gate_status(gs);
    EXPECT_EQ(encoded, (std::vector<std::uint8_t>{0x00}));
    const auto decoded = pfcp_core::decode_gate_status(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_FALSE(decoded->ul_closed);
    EXPECT_FALSE(decoded->dl_closed);
}

TEST(PfcpSessionIes, GateStatusUlClosedDlOpenRoundTrips) {
    pfcp_core::GateStatus gs;
    gs.ul_closed = true;
    gs.dl_closed = false;
    const auto encoded = pfcp_core::encode_gate_status(gs);
    // Real bit positions confirmed from the spec figure: UL Gate in bits 4-3 -> 0x01 << 2 = 0x04.
    EXPECT_EQ(encoded, (std::vector<std::uint8_t>{0x04}));
    const auto decoded = pfcp_core::decode_gate_status(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(decoded->ul_closed);
    EXPECT_FALSE(decoded->dl_closed);
}

TEST(PfcpSessionIes, GateStatusBothClosedRoundTrips) {
    pfcp_core::GateStatus gs;
    gs.ul_closed = true;
    gs.dl_closed = true;
    const auto decoded = pfcp_core::decode_gate_status(pfcp_core::encode_gate_status(gs));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(decoded->ul_closed);
    EXPECT_TRUE(decoded->dl_closed);
}

TEST(PfcpSessionIes, MbrRoundTrips) {
    pfcp_core::Mbr mbr;
    mbr.ul_kbps = 10000;  // 10 Mbps
    mbr.dl_kbps = 100000; // 100 Mbps
    const auto encoded = pfcp_core::encode_mbr(mbr);
    EXPECT_EQ(encoded.size(), 10u); // real, confirmed fixed 10-octet IE
    const auto decoded = pfcp_core::decode_mbr(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->ul_kbps, 10000u);
    EXPECT_EQ(decoded->dl_kbps, 100000u);
}

TEST(PfcpSessionIes, MbrRoundTripsLargeValue) {
    pfcp_core::Mbr mbr;
    mbr.ul_kbps = 0xFFFFFFFFFFULL; // max real 5-octet value (2^40 - 1)
    mbr.dl_kbps = 1;
    const auto decoded = pfcp_core::decode_mbr(pfcp_core::encode_mbr(mbr));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->ul_kbps, 0xFFFFFFFFFFULL);
    EXPECT_EQ(decoded->dl_kbps, 1u);
}

// Gap-closure task #107 part 2 (ADR-0086): PFD Management IEs.

TEST(PfcpPfdIes, ApplicationIdRoundTrips) {
    const auto encoded = pfcp_core::encode_application_id("app-exampleapp");
    EXPECT_EQ(pfcp_core::decode_application_id(encoded), "app-exampleapp");
}

TEST(PfcpPfdIes, PfdContentsRoundTripsAllFourFields) {
    pfcp_core::PfdContents contents;
    contents.flow_description =
        std::vector<std::uint8_t>{'p', 'e', 'r', 'm', 'i', 't', ' ', 'o', 'u', 't'};
    contents.url = std::vector<std::uint8_t>{'h', 't', 't', 'p', ':', '/', '/', 'x'};
    contents.domain_name = std::vector<std::uint8_t>{'e', 'x', '.', 'c', 'o', 'm'};
    contents.custom_content = std::vector<std::uint8_t>{0x01, 0x02, 0x03};

    const auto decoded = pfcp_core::decode_pfd_contents(pfcp_core::encode_pfd_contents(contents));
    ASSERT_TRUE(decoded.has_value());
    ASSERT_TRUE(decoded->flow_description.has_value());
    EXPECT_EQ(*decoded->flow_description, *contents.flow_description);
    ASSERT_TRUE(decoded->url.has_value());
    EXPECT_EQ(*decoded->url, *contents.url);
    ASSERT_TRUE(decoded->domain_name.has_value());
    EXPECT_EQ(*decoded->domain_name, *contents.domain_name);
    ASSERT_TRUE(decoded->custom_content.has_value());
    EXPECT_EQ(*decoded->custom_content, *contents.custom_content);
}

TEST(PfcpPfdIes, PfdContentsRoundTripsOnlyFlowDescription) {
    pfcp_core::PfdContents contents;
    contents.flow_description = std::vector<std::uint8_t>{'x'};

    const auto decoded = pfcp_core::decode_pfd_contents(pfcp_core::encode_pfd_contents(contents));
    ASSERT_TRUE(decoded.has_value());
    ASSERT_TRUE(decoded->flow_description.has_value());
    EXPECT_EQ(*decoded->flow_description, *contents.flow_description);
    EXPECT_FALSE(decoded->url.has_value());
    EXPECT_FALSE(decoded->domain_name.has_value());
    EXPECT_FALSE(decoded->custom_content.has_value());
}

TEST(PfcpPfdIes, PfdContentsEmptyHasNoFieldsSet) {
    const pfcp_core::PfdContents contents;
    const auto encoded = pfcp_core::encode_pfd_contents(contents);
    EXPECT_EQ(encoded.size(), 2u); // just the flags + spare octets, no fields
    const auto decoded = pfcp_core::decode_pfd_contents(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_FALSE(decoded->flow_description.has_value());
    EXPECT_FALSE(decoded->url.has_value());
    EXPECT_FALSE(decoded->domain_name.has_value());
    EXPECT_FALSE(decoded->custom_content.has_value());
}

TEST(PfcpPfdIes, PfdContentsRejectsTooShortBuffer) {
    EXPECT_FALSE(pfcp_core::decode_pfd_contents(std::vector<std::uint8_t>{0x01}).has_value());
}

TEST(PfcpPfdIes, PfdContentsRejectsFlagSetWithTruncatedField) {
    // FD flag set, but no length-prefixed field bytes follow.
    const std::vector<std::uint8_t> bytes{0x01, 0x00};
    EXPECT_FALSE(pfcp_core::decode_pfd_contents(bytes).has_value());
}

TEST(PfcpPfdIes, ApplicationIdsPfdsGroupRoundTripsViaExistingIeCodec) {
    // "Application ID's PFDs" (58) and "PFD context" (59) are grouped IEs with no dedicated codec
    // (same choice CreatePdr/CreateFar already made) -- this confirms the generic encode_ie/
    // decode_ies pair round-trips a real, nested Application ID + PFD context + PFD Contents tree
    // correctly, matching PfcpSessionIes.GroupedIeRoundTripsViaExistingIeCodec's own precedent.
    pfcp_core::PfdContents contents;
    contents.flow_description = std::vector<std::uint8_t>{'x'};

    std::vector<std::uint8_t> pfd_context_ies;
    pfcp_core::encode_ie(pfd_context_ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::PfdContents),
                         pfcp_core::encode_pfd_contents(contents));

    std::vector<std::uint8_t> app_pfds_ies;
    pfcp_core::encode_ie(app_pfds_ies,
                         static_cast<std::uint16_t>(pfcp_core::IeType::ApplicationId),
                         pfcp_core::encode_application_id("app-x"));
    pfcp_core::encode_ie(
        app_pfds_ies, static_cast<std::uint16_t>(pfcp_core::IeType::PfdContext), pfd_context_ies);

    const auto decoded = pfcp_core::decode_ies(app_pfds_ies);
    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->size(), 2u);
    EXPECT_EQ((*decoded)[0].type, static_cast<std::uint16_t>(pfcp_core::IeType::ApplicationId));
    EXPECT_EQ(pfcp_core::decode_application_id((*decoded)[0].value), "app-x");
    EXPECT_EQ((*decoded)[1].type, static_cast<std::uint16_t>(pfcp_core::IeType::PfdContext));

    const auto inner = pfcp_core::decode_ies((*decoded)[1].value);
    ASSERT_TRUE(inner.has_value());
    ASSERT_EQ(inner->size(), 1u);
    EXPECT_EQ((*inner)[0].type, static_cast<std::uint16_t>(pfcp_core::IeType::PfdContents));
    const auto inner_contents = pfcp_core::decode_pfd_contents((*inner)[0].value);
    ASSERT_TRUE(inner_contents.has_value());
    ASSERT_TRUE(inner_contents->flow_description.has_value());
    EXPECT_EQ(*inner_contents->flow_description, *contents.flow_description);
}

// Gap-closure task #107 remaining (ADR-0087): Node Report IEs.

TEST(PfcpCommonIes, NodeReportTypeRoundTrips) {
    pfcp_core::NodeReportType type;
    type.user_plane_path_failure_report = true;
    const auto decoded =
        pfcp_core::decode_node_report_type(pfcp_core::encode_node_report_type(type));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_TRUE(decoded->user_plane_path_failure_report);
}

TEST(PfcpCommonIes, NodeReportTypeFalseRoundTrips) {
    const pfcp_core::NodeReportType type;
    const auto decoded =
        pfcp_core::decode_node_report_type(pfcp_core::encode_node_report_type(type));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_FALSE(decoded->user_plane_path_failure_report);
}

TEST(PfcpCommonIes, RemoteGtpuPeerIpv4RoundTrips) {
    const std::array<std::uint8_t, 4> ip{10, 0, 0, 9};
    const auto bytes = pfcp_core::encode_remote_gtpu_peer_ipv4(ip);
    EXPECT_EQ(bytes, (std::vector<std::uint8_t>{0x02, 10, 0, 0, 9}));
    const auto decoded = pfcp_core::decode_remote_gtpu_peer_ipv4(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, ip);
}

TEST(PfcpCommonIes, RemoteGtpuPeerRejectsV4BitUnset) {
    const std::vector<std::uint8_t> bytes = {0x01, 10, 0, 0, 9}; // V6 bit set, not V4
    EXPECT_FALSE(pfcp_core::decode_remote_gtpu_peer_ipv4(bytes).has_value());
}

TEST(PfcpQfi, EncodesTheSixBitValueAndIgnoresSpareBitsOnDecode) {
    // TS 29.244 V19.6.0 Figure 8.2.89-1: octet 5 = Spare (bits 8-7) | QFI value (bits 6-1).
    EXPECT_EQ(pfcp_core::encode_qfi(9), std::vector<std::uint8_t>{0x09});
    EXPECT_EQ(pfcp_core::encode_qfi(63), std::vector<std::uint8_t>{0x3F});
    EXPECT_EQ(pfcp_core::encode_qfi(0xC5), std::vector<std::uint8_t>{0x05});
    EXPECT_EQ(pfcp_core::decode_qfi({0xC5}), std::optional<std::uint8_t>{5});
    EXPECT_FALSE(pfcp_core::decode_qfi({}).has_value());
    EXPECT_EQ(static_cast<std::uint16_t>(pfcp_core::IeType::Qfi), 124);
}

TEST(PfcpUeIpAddress, DecodesTheIpv4AddressAndTheSdFlag) {
    // TS 29.244 V19.6.0 Figure 8.2.62-1: octet 5 flags (bit 2 V4, bit 3 S/D), then the IPv4
    // address.
    const auto dl = pfcp_core::decode_ue_ip_address_ipv4(
        pfcp_core::encode_ue_ip_address_ipv4({10, 45, 0, 7}, /*destination=*/true));
    ASSERT_TRUE(dl.has_value());
    EXPECT_EQ(dl->ipv4, (std::array<std::uint8_t, 4>{10, 45, 0, 7}));
    EXPECT_TRUE(dl->destination);
    const auto ul = pfcp_core::decode_ue_ip_address_ipv4({0x02, 10, 45, 0, 8});
    ASSERT_TRUE(ul.has_value());
    EXPECT_FALSE(ul->destination);
    // V4 and V6 both set: the IPv4 address comes first and is the one decoded.
    std::vector<std::uint8_t> dual = {0x07, 10, 45, 0, 9};
    dual.resize(dual.size() + 16, 0x20);
    ASSERT_TRUE(pfcp_core::decode_ue_ip_address_ipv4(dual).has_value());
    EXPECT_EQ(pfcp_core::decode_ue_ip_address_ipv4(dual)->ipv4[3], 9);
}

TEST(PfcpUeIpAddress, RejectsAnIeWithoutAnIpv4Address) {
    EXPECT_FALSE(pfcp_core::decode_ue_ip_address_ipv4({}).has_value());
    EXPECT_FALSE(pfcp_core::decode_ue_ip_address_ipv4({0x02, 10, 45, 0}).has_value()); // short
    EXPECT_FALSE(pfcp_core::decode_ue_ip_address_ipv4({0x10}).has_value()); // CHV4, no address
    EXPECT_FALSE(
        pfcp_core::decode_ue_ip_address_ipv4({0x01, 0x20, 0x01, 0x0d, 0xb8}).has_value()); // V6
}

// ADR-0657: the full TS 29.244 V19.6.0 8.2.62 UE IP Address, for IPv6 and IPv4v6 sessions.
TEST(PfcpUeIpAddress, Ipv6PrefixIsEncodedAfterTheIpv4AddressWithTheDefaultSlash64) {
    // 2001:db8:0:5::/64, the interface identifier part zero (the UP function matches the prefix).
    const std::array<std::uint8_t, 16> prefix = {
        0x20, 0x01, 0x0d, 0xb8, 0x00, 0x00, 0x00, 0x05, 0, 0, 0, 0, 0, 0, 0, 0};
    pfcp_core::UeIpAddress dual;
    dual.ipv4 = std::array<std::uint8_t, 4>{10, 45, 0, 9};
    dual.ipv6 = prefix;
    dual.destination = true;
    const auto bytes = pfcp_core::encode_ue_ip_address(dual);
    // Flags V6|V4|S/D = 0x07, no IPv6D or IP6PL (default /64), then IPv4, then IPv6.
    std::vector<std::uint8_t> expected = {0x07, 10, 45, 0, 9};
    expected.insert(expected.end(), prefix.begin(), prefix.end());
    EXPECT_EQ(bytes, expected);
    const auto back = pfcp_core::decode_ue_ip_address(bytes);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->ipv4, dual.ipv4);
    EXPECT_EQ(back->ipv6, dual.ipv6);
    EXPECT_TRUE(back->destination);
    EXPECT_FALSE(back->ipv6_prefix_delegation_bits.has_value());
    EXPECT_FALSE(back->ipv6_prefix_length.has_value());
    // The IPv4-only decoder still reads the IPv4 address of the same IE.
    EXPECT_EQ(pfcp_core::decode_ue_ip_address_ipv4(bytes)->ipv4[3], 9);

    pfcp_core::UeIpAddress v6_only;
    v6_only.ipv6 = prefix;
    const auto v6_bytes = pfcp_core::encode_ue_ip_address(v6_only);
    ASSERT_EQ(v6_bytes.size(), 17u);
    EXPECT_EQ(v6_bytes[0], 0x01); // V6 only, S/D 0 = source (uplink PDI)
    EXPECT_FALSE(pfcp_core::decode_ue_ip_address_ipv4(v6_bytes).has_value());
    EXPECT_EQ(pfcp_core::decode_ue_ip_address(v6_bytes)->ipv6, prefix);
}

TEST(PfcpUeIpAddress, PrefixDelegationBitsAndPrefixLengthOctetsFollowTheAddresses) {
    pfcp_core::UeIpAddress delegated;
    delegated.ipv6 = std::array<std::uint8_t, 16>{0x20, 0x01, 0x0d, 0xb8};
    delegated.ipv6_prefix_delegation_bits = 4; // a /60, 8.2.62 octet r
    const auto d = pfcp_core::encode_ue_ip_address(delegated);
    ASSERT_EQ(d.size(), 18u);
    EXPECT_EQ(d[0], 0x09); // V6 | IPv6D
    EXPECT_EQ(d[17], 4);
    EXPECT_EQ(pfcp_core::decode_ue_ip_address(d)->ipv6_prefix_delegation_bits, 4);

    pfcp_core::UeIpAddress chosen;
    chosen.choose_ipv6 = true;
    chosen.ipv6_prefix_length = 56; // octet s
    const auto c = pfcp_core::encode_ue_ip_address(chosen);
    EXPECT_EQ(c, (std::vector<std::uint8_t>{0x60, 56})); // CHV6 | IP6PL
    const auto c_back = pfcp_core::decode_ue_ip_address(c);
    ASSERT_TRUE(c_back.has_value());
    EXPECT_TRUE(c_back->choose_ipv6);
    EXPECT_FALSE(c_back->ipv6.has_value());
    EXPECT_EQ(c_back->ipv6_prefix_length, 56);
}

TEST(PfcpUeIpAddress, FlagCombinationsTheClauseForbidsAreRefused) {
    pfcp_core::UeIpAddress both;
    both.ipv4 = std::array<std::uint8_t, 4>{10, 0, 0, 1};
    both.choose_ipv4 = true; // V4 with CHV4
    EXPECT_TRUE(pfcp_core::encode_ue_ip_address(both).empty());
    pfcp_core::UeIpAddress no_v6;
    no_v6.ipv4 = std::array<std::uint8_t, 4>{10, 0, 0, 1};
    no_v6.ipv6_prefix_length = 64; // IP6PL without V6/CHV6
    EXPECT_TRUE(pfcp_core::encode_ue_ip_address(no_v6).empty());
    pfcp_core::UeIpAddress d_and_pl;
    d_and_pl.choose_ipv6 = true;
    d_and_pl.ipv6_prefix_delegation_bits = 4;
    d_and_pl.ipv6_prefix_length = 60; // IP6PL needs IPv6D = 0
    EXPECT_TRUE(pfcp_core::encode_ue_ip_address(d_and_pl).empty());

    EXPECT_FALSE(pfcp_core::decode_ue_ip_address({}).has_value());
    EXPECT_FALSE(pfcp_core::decode_ue_ip_address({0x21}).has_value());             // V6 with CHV6
    EXPECT_FALSE(pfcp_core::decode_ue_ip_address({0x01, 0x20, 0x01}).has_value()); // short IPv6
    EXPECT_FALSE(pfcp_core::decode_ue_ip_address({0x08}).has_value());             // IPv6D alone
    EXPECT_TRUE(pfcp_core::decode_ue_ip_address({0x10}).has_value()); // CHV4: no address
}

// ADR-0806: the time-based measurement IEs, TS 29.244 V19.6.0 clause 8.2. Figures 8.2.40-1 (DURAT
// bit 1, VOLUM bit 2, EVENT bit 3), 8.2.19-1 (TIMTH octet 5 bit 3, TIMQU octet 6 bit 2), 8.2.41-1
// (the same two bits in the Usage Report Trigger) and 8.2.14-1 / 8.2.18-1 / 8.2.45-1 / 8.2.51-1
// (Unsigned32 seconds in octets 5 to 8).
TEST(PfcpTimeMeasurement, IeTypesAreTheClause8Values) {
    EXPECT_EQ(static_cast<int>(pfcp_core::IeType::TimeThreshold), 32);
    EXPECT_EQ(static_cast<int>(pfcp_core::IeType::InactivityDetectionTime), 36);
    EXPECT_EQ(static_cast<int>(pfcp_core::IeType::DurationMeasurement), 67);
    EXPECT_EQ(static_cast<int>(pfcp_core::IeType::TimeQuota), 74);
}

TEST(PfcpTimeMeasurement, MeasurementMethodBits) {
    pfcp_core::MeasurementMethod both;
    both.durat = true;
    both.volum = true;
    EXPECT_EQ(pfcp_core::encode_measurement_method(both), (std::vector<std::uint8_t>{0x03}));
    EXPECT_EQ(pfcp_core::decode_measurement_method({0x03}), std::optional(both));
    EXPECT_EQ(pfcp_core::encode_measurement_method({.volum = true}),
              pfcp_core::encode_measurement_method_volume());
    // "At least one bit shall be set to 1".
    EXPECT_FALSE(pfcp_core::decode_measurement_method({0x00}).has_value());
    EXPECT_FALSE(pfcp_core::decode_measurement_method({}).has_value());
}

TEST(PfcpTimeMeasurement, ReportingAndUsageReportTriggerBits) {
    EXPECT_EQ(pfcp_core::encode_reporting_triggers({.timth = true, .timqu = true}),
              (std::vector<std::uint8_t>{0x04, 0x02}));
    EXPECT_EQ(pfcp_core::encode_reporting_triggers({.volth = true, .volqu = true}),
              pfcp_core::encode_reporting_triggers_volume());
    EXPECT_EQ(pfcp_core::encode_usage_report_triggers({.timth = true}),
              (std::vector<std::uint8_t>{0x04, 0x00}));
    EXPECT_EQ(pfcp_core::encode_usage_report_triggers({.timqu = true}),
              (std::vector<std::uint8_t>{0x00, 0x02}));
    EXPECT_EQ(pfcp_core::encode_usage_report_triggers({.volqu = true}),
              pfcp_core::encode_usage_report_trigger_volqu());
    EXPECT_EQ(pfcp_core::encode_usage_report_triggers({.termr = true}),
              pfcp_core::encode_usage_report_trigger_termr());
    const pfcp_core::UsageReportTriggerFlags several{
        .volth = true, .timth = true, .volqu = false, .timqu = true, .termr = false};
    EXPECT_EQ(
        pfcp_core::decode_usage_report_triggers(pfcp_core::encode_usage_report_triggers(several)),
        several);
}

TEST(PfcpTimeMeasurement, SecondsAreUnsigned32) {
    EXPECT_EQ(pfcp_core::encode_seconds(3600), (std::vector<std::uint8_t>{0, 0, 0x0E, 0x10}));
    EXPECT_EQ(pfcp_core::decode_seconds({0, 0, 0x0E, 0x10}), std::optional<std::uint32_t>(3600));
    // Octets 9 to (n+4) "present only if explicitly specified": the first four still decode.
    EXPECT_EQ(pfcp_core::decode_seconds({0, 0, 0, 60, 0xAA}), std::optional<std::uint32_t>(60));
    EXPECT_FALSE(pfcp_core::decode_seconds({0, 0, 60}).has_value());
}

// ADR-1048: every parameter of a message by its name in TS 29.244, for a price.
TEST(PfcpJson, NamesGroupsAndValues) {
    const auto put = [](std::vector<std::uint8_t>& to,
                        std::uint16_t type,
                        const std::vector<std::uint8_t>& value) {
        pfcp_core::encode_ie(to, type, value);
    };
    std::vector<std::uint8_t> report;
    put(report, 81, pfcp_core::encode_urr_id(7));
    put(report, 66, {0x0b, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 9});
    put(report, 67, pfcp_core::encode_seconds(60));
    std::vector<std::uint8_t> second;
    put(second, 81, pfcp_core::encode_urr_id(8));
    std::vector<std::uint8_t> ies;
    put(ies, 80, report);                         // Usage Report (Session Report Request)
    put(ies, 80, second);                         // the first counts
    put(ies, 26, {0, 0, 0, 1, 0, 0, 0, 0, 2, 0}); // MBR, kbit/s
    put(ies, 257, {1, 0, 0, 0x0a});
    put(ies, 22, {'i', 'm', 's'});
    put(ies, 124, {0x05});
    put(ies, 39, {0x02});     // Report Type: flags
    put(ies, 0x7ffe, {0x01}); // not of this specification
    const auto known = pfcp_core::message_json(ies);
    EXPECT_EQ(known.at("Usage-Report-Session-Report-Request").at("URR-ID"), 7);
    EXPECT_EQ(known.at("Usage-Report-Session-Report-Request").at("Duration-Measurement"), 60);
    EXPECT_EQ(known.at("MBR"), (nlohmann::json{{"uplink", 256}, {"downlink", 512}}));
    EXPECT_EQ(known.at("S-NSSAI"), (nlohmann::json{{"sst", 1}, {"sd", "00000a"}}));
    EXPECT_EQ(known.at("Network-Instance"), "ims");
    EXPECT_EQ(known.at("QFI"), 5);
    EXPECT_EQ(known.at("Report-Type"), "02");
    EXPECT_EQ(known.size(), 6u);
    // Truncated and foreign bytes do no harm.
    EXPECT_TRUE(pfcp_core::message_json({0, 66, 0, 9, 1}).empty());
    std::vector<std::uint8_t> cut;
    put(cut, 66, {0x01, 0, 0});
    EXPECT_TRUE(pfcp_core::message_json(cut).empty());
}

TEST(PfcpJson, AVolumeHasTheNumbersItsFlagsSay) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies, 66, pfcp_core::encode_volume_measurement(5'000'000'000, 2, 3));
    const auto volume = pfcp_core::message_json(ies).at("Volume-Measurement");
    EXPECT_EQ(volume.at("total"), 5'000'000'000);
    EXPECT_EQ(volume.at("uplink"), 2);
    EXPECT_EQ(volume.at("downlink"), 3);
}

TEST(PfcpJson, ARuleThatCanNeverMatchIsRefused) {
    EXPECT_EQ(pfcp_core::message_name(pfcp_core::MessageType::SessionReportRequest),
              "Session-Report-Request");
    const auto wrong = [](const char* message, const char* pointer) {
        return pfcp_core::unknown_parameter(message, pointer).value_or("");
    };
    const std::string report = "/Usage-Report-Session-Report-Request";
    EXPECT_EQ(wrong("Session-Report-Request", (report + "/Volume-Measurement/total").c_str()), "");
    EXPECT_EQ(wrong("Session-Report-Request", (report + "/URR-ID").c_str()), "");
    EXPECT_NE(wrong("Session-Report-Request", report.c_str()), "") << "a group has no value";
    EXPECT_NE(wrong("Session-Report-Request", (report + "/Volume-Measurement").c_str()), "");
    EXPECT_NE(wrong("Session-Report-Request", (report + "/Volume-Measurement/all").c_str()), "");
    EXPECT_NE(wrong("Session-Report-Request", (report + "/URR-ID/x").c_str()), "");
    EXPECT_NE(wrong("Session-Report-Request", "/Colour"), "");
    // Known elements, but not in this message or group.
    EXPECT_NE(wrong("Session-Report-Request", "/Create-PDR/PDR-ID"), "");
    EXPECT_NE(wrong("Session-Report-Request", (report + "/FAR-ID").c_str()), "");
    EXPECT_NE(wrong("Session-Repeat-Request", "/Cause"), "");
}
