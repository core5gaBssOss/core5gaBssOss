// ADR-0924: the PFCP messages between an anchor SMF and an I-SMF (TS 29.244 Annex D).

#include <algorithm>
#include <string>

#include "offloading.hpp"
#include "pcc_flows.hpp"
#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/ie.hpp"

#include <gtest/gtest.h>

namespace {

using namespace smf::offload;
using pfcp_core::IeType;
using pfcp_core::MessageType;

void put(Bytes& out, IeType type, const Bytes& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}
std::vector<Bytes> all(const Bytes& in, IeType type) {
    std::vector<Bytes> out;
    const auto ies = pfcp_core::decode_ies(in);
    for (const auto& ie : ies.value_or(std::vector<pfcp_core::Ie>{})) {
        if (ie.type == static_cast<std::uint16_t>(type)) {
            out.push_back(ie.value);
        }
    }
    return out;
}
bool has(const Bytes& in, IeType type, const Bytes& value) {
    const auto found = all(in, type);
    return std::ranges::find(found, value) != found.end();
}

const pfcp_core::UeAddresses kUe(std::array<std::uint8_t, 4>{10, 45, 0, 2});

// What this SMF sends an uplink classifier of its own for one flow with a quota.
Bytes own_rules() {
    smf::pcc::SdfFlow flow;
    flow.pcc_rule_id = "site";
    flow.precedence = 90;
    flow.flow_descriptions = {"permit out ip from 10.99.1.0/24 to assigned"};
    flow.rating_group = 2;
    flow.online = true;
    flow.uplink_pdr_id = smf::pcc::kFirstUplinkPdrId;
    flow.downlink_pdr_id = smf::pcc::kFirstDownlinkPdrId;
    flow.qer_id = smf::pcc::kFirstQerId;
    flow.urr_id = smf::pcc::kFirstUrrId;
    flow.local = true;
    const std::map<std::int64_t, std::uint64_t> granted{{2, 5000000}};
    Bytes out;
    smf::pcc::append_establishment_ies(
        out, {flow}, kUe, granted, {}, /*session_qer=*/true, /*traffic_endpoint=*/true);
    smf::pcc::append_downlink_ies(out, {flow}, kUe, granted);
    return out;
}

std::vector<N4Message> first_messages() {
    const auto out = rules_for_i_smf(
        {.node = {127, 0, 0, 1}, .cp_seid = 77, .ue = kUe, .dnai = "site-1", .first = true},
        own_rules());
    EXPECT_TRUE(out.has_value()) << (out.has_value() ? "" : out.error());
    return out.value_or(std::vector<N4Message>{});
}

TEST(Offloading, OneMessageForTheClassifierAndOneForTheLocalAnchor) {
    const auto messages = first_messages();
    ASSERT_EQ(messages.size(), 2U);
    EXPECT_EQ(messages[0].type, MessageType::SessionEstablishmentRequest);
    EXPECT_EQ(messages[0].dnai, "");
    EXPECT_EQ(messages[1].dnai, "site-1");
    EXPECT_TRUE(all(messages[0].ies, IeType::CreateUrr).empty());
    ASSERT_EQ(all(messages[1].ies, IeType::CreateUrr).size(), 1U);
    EXPECT_TRUE(has(all(messages[1].ies, IeType::CreateUrr)[0],
                    IeType::UrrId,
                    pfcp_core::encode_urr_id(256 + smf::pcc::kFirstUrrId)));
    for (const auto& message : messages) {
        for (const auto& pdr : all(message.ies, IeType::CreatePdr)) {
            // 256 and more, no tunnels, no header removal, no QER of the I-SMF's Session-AMBR.
            EXPECT_NE(all(pdr, IeType::PdrId).at(0)[0], 0);
            EXPECT_TRUE(all(pdr, IeType::OuterHeaderRemoval).empty());
            EXPECT_FALSE(
                has(pdr, IeType::QerId, pfcp_core::encode_qer_id(smf::pcc::kSessionQerId)));
            EXPECT_EQ(all(all(pdr, IeType::Pdi).at(0), IeType::TrafficEndpointId).size(), 1U);
            EXPECT_TRUE(all(all(pdr, IeType::Pdi).at(0), IeType::FTeid).empty());
        }
    }
}

TEST(Offloading, TheyTravelInAMultipartBody) {
    const auto messages = first_messages();
    nlohmann::json body = nlohmann::json::object();
    std::vector<sbi_core::multipart::Part> parts(1);
    add_to(body, parts, messages);
    EXPECT_EQ(body.at("n4Info").at("n4MessageType"), "PFCP_SES_EST_REQ");
    EXPECT_FALSE(body.at("n4Info").contains("n4DnaiInfo"));
    EXPECT_EQ(body.at("n4InfoExt1").at("n4DnaiInfo").at("dnai"), "site-1");
    parts.front().content_type = "application/json";
    parts.front().body = body.dump();
    const auto encoded = sbi_core::multipart::encode(parts);
    const auto read = read_from(encoded.content_type_header, encoded.body);
    ASSERT_TRUE(read.has_value()) << read.error();
    ASSERT_EQ(read->size(), 2U);
    EXPECT_EQ((*read)[1].dnai, "site-1");
    EXPECT_EQ((*read)[1].ies, messages[1].ies);
    // One that is cut off.
    parts.back().body.resize(parts.back().body.size() - 1);
    const auto cut = sbi_core::multipart::encode(parts);
    EXPECT_FALSE(read_from(cut.content_type_header, cut.body).has_value());
    EXPECT_TRUE(read_from("application/json", "{}")->empty());
}

TEST(Offloading, TheISmfMergesThemAndCanTakeThemBack) {
    Installed installed;
    const auto rules = rules_for_upf(first_messages(), kUe, installed);
    ASSERT_TRUE(rules.has_value()) << rules.error();
    const auto pdrs = all(*rules, IeType::CreatePdr);
    ASSERT_EQ(pdrs.size(), 2U);
    EXPECT_EQ(all(pdrs[0], IeType::OuterHeaderRemoval).size() +
                  all(pdrs[1], IeType::OuterHeaderRemoval).size(),
              1U);
    for (const auto& pdr : pdrs) {
        EXPECT_TRUE(has(pdr, IeType::QerId, pfcp_core::encode_qer_id(smf::pcc::kSessionQerId)));
        EXPECT_EQ(all(pdr, IeType::UrrId).size(), 1U) << "everything is counted";
    }
    EXPECT_TRUE(all(*rules, IeType::CreateTrafficEndpoint).empty());
    EXPECT_TRUE(all(*rules, IeType::CreateFar).empty());
    ASSERT_FALSE(installed.flows.empty());
    EXPECT_EQ(installed.flows[0], "permit out ip from 10.99.1.0/24 to assigned");
    EXPECT_EQ(installed_from(to_json(installed)).pdrs, installed.pdrs);

    const auto removal = rules_for_upf(deletion_for_i_smf("site-1"), kUe, installed);
    ASSERT_TRUE(removal.has_value());
    EXPECT_EQ(all(*removal, IeType::RemovePdr).size(), 2U);
    EXPECT_EQ(all(*removal, IeType::RemoveUrr).size(), 1U);
    EXPECT_TRUE(installed.pdrs.empty() && installed.urrs.empty() && installed.flows.empty());
}

TEST(Offloading, RulesThatWouldLetTrafficThroughUncountedAreRefused) {
    const auto refused = [](Bytes ies, const std::string& dnai) {
        Installed installed;
        return !rules_for_upf({{.type = MessageType::SessionModificationRequest,
                                .dnai = dnai,
                                .seid = 0,
                                .sequence_number = 0,
                                .ies = std::move(ies)}},
                              kUe,
                              installed)
                    .has_value();
    };
    Bytes urr;
    put(urr, IeType::UrrId, pfcp_core::encode_urr_id(300));
    Bytes create;
    put(create, IeType::CreateUrr, urr);
    EXPECT_FALSE(refused(create, "site-1"));
    EXPECT_TRUE(refused(create, "")) << "a URR for the classifier, which nothing would count";
    Bytes low;
    put(low, IeType::UrrId, pfcp_core::encode_urr_id(10));
    Bytes create_low;
    put(create_low, IeType::CreateUrr, low);
    EXPECT_TRUE(refused(create_low, "site-1")) << "an ID of the I-SMF";
    Bytes unknown;
    put(unknown, IeType::CreateBar, {});
    EXPECT_TRUE(refused(unknown, "site-1"));
    EXPECT_TRUE(refused({0, 1, 0, 9, 1}, "site-1")) << "cut off";
}

TEST(Offloading, UsageComesBackWithTheAnchorsOwnId) {
    Bytes report;
    put(report, IeType::UrrId, pfcp_core::encode_urr_id(266));
    put(report, IeType::VolumeMeasurement, pfcp_core::encode_volume_measurement(1000, 400, 600));
    Bytes upf;
    put(upf, IeType::Cause, pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
    put(upf, IeType::UsageReportSessionModification, report);

    // In the answer to a deletion of the anchor.
    const auto answers =
        answers_to(deletion_for_i_smf("site-1"), 77, 5, {127, 0, 0, 2}, /*accepted=*/true, upf);
    ASSERT_EQ(answers.size(), 2U);
    EXPECT_EQ(answers[1].type, MessageType::SessionDeletionResponse);
    EXPECT_EQ(answers[1].seid, 77U);
    const auto own = answer_of_i_smf(answers);
    ASSERT_TRUE(own.has_value());
    const auto usage = all(*own, IeType::UsageReportSessionDeletion);
    ASSERT_EQ(usage.size(), 1U);
    EXPECT_TRUE(has(usage[0], IeType::UrrId, pfcp_core::encode_urr_id(10)));

    // In the last report, when the I-SMF ends the session.
    const auto last = deletion_answer(last_report(upf));
    ASSERT_TRUE(last.has_value());
    ASSERT_EQ(all(*last, IeType::UsageReportSessionDeletion).size(), 1U);
    EXPECT_FALSE(deletion_answer({}).has_value()) << "no report is not an answer without usage";

    // A refusal is one, whichever message it is for.
    const auto no =
        answer_of_i_smf(answers_to(deletion_for_i_smf("site-1"), 77, 5, {127, 0, 0, 2}, false, {}));
    ASSERT_TRUE(no.has_value());
    EXPECT_TRUE(
        has(*no, IeType::Cause, pfcp_core::encode_cause(pfcp_core::Cause::RequestRejected)));
    // An ID that this SMF cannot have given.
    Bytes foreign;
    put(foreign, IeType::UrrId, pfcp_core::encode_urr_id(3));
    Bytes request;
    put(request, IeType::UsageReport, foreign);
    EXPECT_FALSE(report_of_i_smf(request).has_value());
}

} // namespace
