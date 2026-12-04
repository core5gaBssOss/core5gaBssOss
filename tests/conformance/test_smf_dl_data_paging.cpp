// ADR-0660: the SMF part of the network triggered service request for downlink data (TS 23.502
// V19.9.0 4.2.3.3 steps 2a-3c) and AN release (4.2.6 step 6a), at unit level. The call flow
// against the real SMF binary is tests/integration/test_smf_dl_data_paging.cpp.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <vector>

#include "dl_data_paging.hpp"
#include "downlink_rule.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using smf::dl_paging::AmfAnswer;
using smf::dl_paging::Decision;

// The Update FAR of a Session Modification Request's IEs: its FAR ID and Apply Action value.
struct UpdateFar {
    std::uint32_t far_id = 0;
    std::vector<std::uint8_t> apply_action;
};
std::optional<UpdateFar> update_far_of(const std::vector<std::uint8_t>& ies_bytes) {
    const auto ies = pfcp_core::decode_ies(ies_bytes);
    if (!ies.has_value() || ies->size() != 1 ||
        (*ies)[0].type != static_cast<std::uint16_t>(pfcp_core::IeType::UpdateFar)) {
        return std::nullopt;
    }
    const auto inner = pfcp_core::decode_ies((*ies)[0].value);
    if (!inner.has_value()) {
        return std::nullopt;
    }
    const auto* far_id =
        pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(pfcp_core::IeType::FarId));
    const auto* action =
        pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(pfcp_core::IeType::ApplyAction));
    if (far_id == nullptr || action == nullptr) {
        return std::nullopt;
    }
    const auto id = pfcp_core::decode_far_id(far_id->value);
    if (!id.has_value()) {
        return std::nullopt;
    }
    return UpdateFar{*id, action->value};
}

std::vector<std::uint8_t> report_ies(const std::vector<std::uint8_t>& report_type,
                                     const std::optional<std::vector<std::uint16_t>>& pdr_ids) {
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(
        ies, static_cast<std::uint16_t>(pfcp_core::IeType::ReportType), report_type);
    if (pdr_ids.has_value()) {
        std::vector<std::uint8_t> report;
        for (const auto id : *pdr_ids) {
            pfcp_core::encode_ie(report,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                                 pfcp_core::encode_pdr_id(id));
        }
        pfcp_core::encode_ie(
            ies, static_cast<std::uint16_t>(pfcp_core::IeType::DownlinkDataReport), report);
    }
    return ies;
}

} // namespace

// TS 29.244 V19.6.0 8.2.26: BUFF is bit 3, NOCP bit 4, DROP bit 1 of octet 5.
TEST(SmfDlDataPaging, ApplyActionBitsAreTheClause8_2_26Ones) {
    EXPECT_EQ(pfcp_core::encode_apply_action_buffer_notify_cp(), (std::vector<std::uint8_t>{0x0C}));
    EXPECT_EQ(pfcp_core::encode_apply_action_drop(), (std::vector<std::uint8_t>{0x01}));
    EXPECT_FALSE(pfcp_core::decode_apply_action_has_forward(pfcp_core::encode_apply_action_drop()));
}

// TS 23.502 4.2.6 step 6a and 4.2.3.3 step 3c: one Update FAR for the downlink FAR.
TEST(SmfDlDataPaging, BufferingOnAndDiscardUpdateTheDownlinkFar) {
    const auto on = update_far_of(smf::dl_paging::build_buffering_on_ies());
    ASSERT_TRUE(on.has_value());
    EXPECT_EQ(on->far_id, smf::kDlFarId);
    EXPECT_EQ(on->apply_action, (std::vector<std::uint8_t>{0x0C}));

    const auto discard = update_far_of(smf::dl_paging::build_discard_ies());
    ASSERT_TRUE(discard.has_value());
    EXPECT_EQ(discard->far_id, smf::kDlFarId);
    EXPECT_EQ(discard->apply_action, (std::vector<std::uint8_t>{0x01}));
}

// TS 29.244 8.2.21 (DLDR is bit 1) and Table 7.5.8.2-1 (PDR ID is M, may repeat).
TEST(SmfDlDataPaging, DownlinkDataReportNeedsDldrAndAPdrId) {
    const auto dldr = pfcp_core::encode_report_type_downlink_data_report();
    EXPECT_EQ(dldr, (std::vector<std::uint8_t>{0x01}));

    const auto one = smf::dl_paging::downlink_data_report_pdr_ids(report_ies(dldr, {{2}}));
    ASSERT_TRUE(one.has_value());
    EXPECT_EQ(*one, (std::vector<std::uint16_t>{2}));

    const auto two = smf::dl_paging::downlink_data_report_pdr_ids(report_ies(dldr, {{2, 7}}));
    ASSERT_TRUE(two.has_value());
    EXPECT_EQ(*two, (std::vector<std::uint16_t>{2, 7}));

    // "Several bits may be set": DLDR together with USAR still reports downlink data.
    const std::vector<std::uint8_t> both{0x03};
    EXPECT_TRUE(smf::dl_paging::downlink_data_report_pdr_ids(report_ies(both, {{2}})).has_value());

    // A usage report alone, DLDR without the grouped IE, and a grouped IE without a PDR ID are not
    // downlink data reports.
    EXPECT_FALSE(smf::dl_paging::downlink_data_report_pdr_ids(
                     report_ies(pfcp_core::encode_report_type_usage_report(), {{2}}))
                     .has_value());
    EXPECT_FALSE(
        smf::dl_paging::downlink_data_report_pdr_ids(report_ies(dldr, std::nullopt)).has_value());
    EXPECT_FALSE(
        smf::dl_paging::downlink_data_report_pdr_ids(report_ies(dldr, std::vector<std::uint16_t>{}))
            .has_value());
}

// TS 23.502 4.2.3.3 step 3a: when the SMF contacts the AMF.
TEST(SmfDlDataPaging, DecisionFollowsStep3a) {
    EXPECT_EQ(smf::dl_paging::decide(json::object()), Decision::kUserPlaneNotIdle);
    EXPECT_EQ(smf::dl_paging::decide(json{{"upCnxState", "ACTIVATED"}}),
              Decision::kUserPlaneNotIdle);
    EXPECT_EQ(smf::dl_paging::decide(json{{"upCnxState", "DEACTIVATED"}}), Decision::kNotifyAmf);
    EXPECT_EQ(
        smf::dl_paging::decide(json{{"upCnxState", "DEACTIVATED"}, {"dlDataPagingPending", true}}),
        Decision::kAlreadyPaging);
    EXPECT_EQ(smf::dl_paging::decide(json{{"upCnxState", "DEACTIVATED"},
                                          {"dlDataPagingPending", true},
                                          {"ueUnreachableForDlData", true}}),
              Decision::kUeUnreachable);
}

// TS 29.518 V19.8.0 5.2.2.3.1 and Table 6.1.7.3-1.
TEST(SmfDlDataPaging, AmfAnswersAreClassifiedByStatusAndCause) {
    EXPECT_EQ(smf::dl_paging::classify_amf_answer(200, R"({"cause":"N1_N2_TRANSFER_INITIATED"})"),
              AmfAnswer::kAccepted);
    EXPECT_EQ(smf::dl_paging::classify_amf_answer(202, R"({"cause":"ATTEMPTING_TO_REACH_UE"})"),
              AmfAnswer::kAccepted);
    EXPECT_EQ(smf::dl_paging::classify_amf_answer(504, R"({"error":{"cause":"UE_NOT_REACHABLE"}})"),
              AmfAnswer::kUnreachable);
    EXPECT_EQ(
        smf::dl_paging::classify_amf_answer(504, R"({"error":{"cause":"UE_NOT_RESPONDING"}})"),
        AmfAnswer::kUnreachable);
    EXPECT_EQ(smf::dl_paging::classify_amf_answer(403, R"({"cause":"UE_IN_NON_ALLOWED_AREA"})"),
              AmfAnswer::kUnreachable);
    EXPECT_EQ(smf::dl_paging::classify_amf_answer(
                  409, R"({"error":{"cause":"HIGHER_PRIORITY_REQUEST_ONGOING"}})"),
              AmfAnswer::kTemporary);
    EXPECT_EQ(smf::dl_paging::classify_amf_answer(
                  409, R"({"error":{"cause":"TEMPORARY_REJECT_HANDOVER_ONGOING"}})"),
              AmfAnswer::kTemporary);
    EXPECT_EQ(smf::dl_paging::classify_amf_answer(504, R"({"error":{"cause":"OTHER"}})"),
              AmfAnswer::kFailed);
    EXPECT_EQ(smf::dl_paging::classify_amf_answer(500, "not json"), AmfAnswer::kFailed);
}

TEST(SmfDlDataPaging, SessionRefBySeidMapsAndForgets) {
    smf::dl_paging::SessionRefBySeid refs;
    refs.put(7, "ref-7");
    ASSERT_TRUE(refs.get(7).has_value());
    EXPECT_EQ(*refs.get(7), "ref-7");
    EXPECT_FALSE(refs.get(8).has_value());
    refs.remove(7);
    EXPECT_FALSE(refs.get(7).has_value());
}
