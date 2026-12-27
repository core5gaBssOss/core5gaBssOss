// ADR-0922: what the two SMFs of a PDU session tell each other over N16 and N16a (TS 29.502
// PduSessionCreateData, PduSessionCreatedData, VsmfUpdateData), and what the UE's messages (TS
// 24.501) become on the way.

#include <string>
#include <thread>
#include <vector>

#include "n16.hpp"
#include "nas_5gsm_codec.hpp"
#include "pdu_session_modification.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using smf::n16::Bytes;

const Bytes kPcoAsked{0x7B, 0x00, 0x04, 0x80, 0x00, 0x0D, 0x00};

smf::n2::QosFlowSetup qos(std::uint8_t qfi, long five_qi) {
    smf::n2::QosFlowSetup out;
    out.qfi = qfi;
    out.five_qi = five_qi;
    out.arp_priority_level = 3;
    out.arp_may_trigger_pre_emption = true;
    return out;
}

smf::pcc::SdfFlow voice() {
    smf::pcc::SdfFlow out;
    out.pcc_rule_id = "voice";
    out.precedence = 10;
    out.flow_descriptions = {"permit out 17 from 10.9.9.9 5004 to assigned"};
    out.qos = qos(1, 1);
    out.qos.gbr = smf::n2::QosFlowSetup::Gbr{.mfbr_dl_bps = 128'000,
                                             .mfbr_ul_bps = 96'000,
                                             .gfbr_dl_bps = 64'000,
                                             .gfbr_ul_bps = 48'000};
    out.uplink_pdr_id = 10;
    out.downlink_pdr_id = 20;
    out.qer_id = 10;
    out.urr_id = 10;
    return out;
}

TEST(N16, Base64IsReadAndWritten) {
    for (const auto& [bytes, text] : {std::pair{Bytes{}, ""},
                                      std::pair{Bytes{0x01}, "AQ=="},
                                      std::pair{Bytes{0x01, 0xFF}, "Af8="},
                                      std::pair{Bytes{0x01, 0xFF, 0x00}, "Af8A"}}) {
        EXPECT_EQ(smf::n16::base64(bytes), text);
        EXPECT_EQ(smf::n16::from_base64(text), bytes);
    }
    EXPECT_FALSE(smf::n16::from_base64("Af8").has_value());
    EXPECT_FALSE(smf::n16::from_base64("A?==").has_value());
}

// TS 29.502 5.2.3.1: the header and the IEs that have a member of their own do not go in
// n1SmInfoFromUe.
TEST(N16, TheRequestOfTheUeReachesTheAnchorWithoutItsHeader) {
    Bytes message{0x2E, 5, 7, 0xC1, 0x00, 0xFF, 0x91, 0xB1, 0x28, 0x01, 0x00};
    message.insert(message.end(), kPcoAsked.begin(), kPcoAsked.end());
    const auto request = smf::n16::read_request(message);
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->pdu_session_id, 5);
    EXPECT_EQ(request->pti, 7);
    EXPECT_TRUE(request->always_on);
    Bytes info{0xC1, 0x91, 0x28, 0x01, 0x00};
    info.insert(info.end(), kPcoAsked.begin(), kPcoAsked.end());
    EXPECT_EQ(request->n1_info, info);

    const auto again = smf::nas5gsm::decode_establishment_request(
        smf::n16::establishment_request(5, request->n1_info));
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->pdu_session_type,
              smf::nas5gsm::decode_establishment_request(message)->pdu_session_type);

    sbi_gen::SmContextCreateData_Nsmf_PDUSession asked =
        json{{"servingNfId", "4947a69a-f61b-4bc1-b9da-47c9c5d14b01"},
             {"servingNetwork", {{"mcc", "001"}, {"mnc", "01"}}},
             {"anType", "3GPP_ACCESS"},
             {"smContextStatusUri", "https://amf/status"},
             {"supi", "imsi-1"},
             {"pduSessionId", 5},
             {"dnn", "internet"},
             {"sNssai", {{"sst", 1}}},
             {"hplmnSnssai", {{"sst", 2}}}};
    const smf::ulcl::Tunnel tunnel{0xAB, {10, 0, 0, 9}};
    const auto roaming =
        smf::n16::create_data(asked, {"id", "https://v/1", tunnel, true}, *request);
    EXPECT_NO_THROW(roaming.get<sbi_gen::PduSessionCreateData>());
    EXPECT_EQ(roaming.at("vsmfPduSessionUri"), "https://v/1");
    EXPECT_EQ(roaming.at("vcnTunnelInfo"),
              (json{{"ipv4Addr", "10.0.0.9"}, {"gtpTeid", "000000AB"}}));
    EXPECT_EQ(roaming.at("sNssai"), (json{{"sst", 2}})) << "the home network's";
    EXPECT_EQ(roaming.at("maxIntegrityProtectedDataRateUl"), "64_KBPS");
    EXPECT_EQ(roaming.at("maxIntegrityProtectedDataRateDl"), "MAX_UE_RATE");
    EXPECT_FALSE(roaming.contains("smContextStatusUri"));
    const auto inside =
        smf::n16::create_data(asked, {"id", "https://i/1", tunnel, false}, *request);
    EXPECT_EQ(inside.at("ismfId"), "id");
    EXPECT_TRUE(inside.contains("icnTunnelInfo"));
    EXPECT_FALSE(inside.contains("vsmfId"));
    EXPECT_EQ(inside.at("sNssai"), (json{{"sst", 1}}));
}

// The anchor's Accept, taken apart for N16 and put together again by the serving SMF, is the one
// that the anchor would have sent itself.
TEST(N16, TheAcceptOfTheAnchorIsTheOneTheUeGets) {
    const auto flow = voice();
    smf::nas5gsm::PduAddress address;
    address.pdu_session_type = smf::nas5gsm::kPduSessionTypeIpv4v6;
    address.ipv4 = {{10, 45, 0, 7}};
    address.ipv6_interface_id = {{0, 1, 2, 3, 4, 5, 6, 7}};
    const auto accept_with = [&](std::uint8_t pti) {
        auto out =
            smf::nas5gsm::encode_establishment_accept(5,
                                                      pti,
                                                      "10 Mbps",
                                                      "20 Mbps",
                                                      9,
                                                      address,
                                                      std::uint8_t{50},
                                                      {smf::pcc::nas_qos_rule(flow, 0)},
                                                      {smf::pcc::nas_qos_flow_description(flow)});
        EXPECT_TRUE(out.has_value());
        out->insert(out->end(), kPcoAsked.begin(), kPcoAsked.end());
        return *out;
    };
    Bytes n1_info;
    const auto created = smf::n16::created_data(accept_with(0),
                                                {qos(9, 9), flow.qos},
                                                "10 Mbps",
                                                "20 Mbps",
                                                "2001:db8:1::/64",
                                                {"id", {0x1234, {10, 0, 0, 1}}, false},
                                                n1_info);
    ASSERT_TRUE(created.has_value());
    EXPECT_EQ(created->at("pduSessionType"), "IPV4V6");
    EXPECT_EQ(created->at("sscMode"), "1");
    EXPECT_EQ(created->at("ueIpv4Address"), "10.45.0.7");
    EXPECT_EQ(created->at("ueIpv6InterfaceId"), "0001020304050607");
    EXPECT_EQ(created->at("cnTunnelInfo").at("gtpTeid"), "00001234");
    const auto& flows = created->at("qosFlowsSetupList");
    ASSERT_EQ(flows.size(), 2U);
    EXPECT_EQ(flows[0].at("defaultQosRuleInd"), true);
    EXPECT_EQ(flows[1].at("defaultQosRuleInd"), false);
    EXPECT_EQ(flows[1].at("qosFlowProfile").at("gbrQosFlowInfo").at("guaFbrUl"), "48000 bps");
    Bytes expected_info{0xC2, 0x59, 50};
    expected_info.insert(expected_info.end(), kPcoAsked.begin(), kPcoAsked.end());
    EXPECT_EQ(n1_info, expected_info);

    smf::n16::UeRequest request;
    request.pdu_session_id = 5;
    request.pti = 7;
    const auto read =
        smf::n16::read_created(created->get<sbi_gen::PduSessionCreatedData>(), n1_info, request);
    ASSERT_TRUE(read.has_value()) << read.error();
    EXPECT_EQ(read->accept, accept_with(7));
    EXPECT_EQ(read->anchor.teid, 0x1234U);
    ASSERT_EQ(read->flows.size(), 2U);
    EXPECT_EQ(read->flows[0].qos.qfi, 9);
    EXPECT_EQ(read->flows[1].qos.arp_priority_level, 3);
    ASSERT_TRUE(read->flows[1].qos.gbr.has_value());
    EXPECT_EQ(read->flows[1].qos.gbr->mfbr_ul_bps, 96'000U);

    auto without = *created;
    without.erase("cnTunnelInfo");
    EXPECT_FALSE(
        smf::n16::read_created(without.get<sbi_gen::PduSessionCreatedData>(), n1_info, request)
            .has_value());
    auto broken = *created;
    broken["qosFlowsSetupList"][0]["qosRules"] = "AQ==";
    EXPECT_FALSE(
        smf::n16::read_created(broken.get<sbi_gen::PduSessionCreatedData>(), n1_info, request)
            .has_value());
}

TEST(N16, AModificationIsTheSameCommandAsWithoutAnotherSmf) {
    const auto flow = voice();
    const auto body = smf::n16::modification({flow}, {}, {});
    const auto change = smf::n16::read_modification(body.get<sbi_gen::VsmfUpdateData>(), {}, 5);
    ASSERT_TRUE(change.has_value());
    EXPECT_EQ(
        change->command,
        smf::modification::encode_command(
            5, 0, {smf::pcc::nas_qos_rule(flow, 0)}, {smf::pcc::nas_qos_flow_description(flow)}));
    ASSERT_EQ(change->flows.size(), 1U);
    EXPECT_EQ(smf::modification::encode_modify_request_transfer(change->flows, {}),
              smf::modification::encode_modify_request_transfer({flow.qos}, {}));

    const auto gone = smf::n16::read_modification(
        smf::n16::modification({}, {}, {flow}).get<sbi_gen::VsmfUpdateData>(), {}, 5);
    ASSERT_TRUE(gone.has_value());
    EXPECT_EQ(gone->released_qfis, (std::vector<std::uint8_t>{1}));
    EXPECT_EQ(gone->command,
              smf::modification::encode_command(
                  5, 0, {}, {}, {smf::pcc::nas_qos_rule_id(0)}, {std::uint8_t{1}}));

    // Other bit rates only: the rule stays as it is.
    const auto rates = smf::n16::read_modification(
        smf::n16::modification({}, {flow}, {}).get<sbi_gen::VsmfUpdateData>(), {}, 5);
    ASSERT_TRUE(rates.has_value());
    auto description = smf::pcc::nas_qos_flow_description(flow);
    description.modify = true;
    EXPECT_EQ(rates->command, smf::modification::encode_command(5, 0, {}, {description}));

    const auto stored = smf::n16::flows_from_context(smf::n16::to_json(change->flows));
    ASSERT_EQ(stored.size(), 1U);
    EXPECT_EQ(stored[0].gbr->gfbr_dl_bps, 64'000U);
}

TEST(N16, OneAnswerPerSessionAndNotTooManyWaiting) {
    using namespace std::chrono_literals;
    smf::n16::Answers answers(1);
    EXPECT_FALSE(answers.arrived("a", {})) << "nobody waits";
    ASSERT_TRUE(answers.expect("a"));
    EXPECT_FALSE(answers.expect("a"));
    EXPECT_FALSE(answers.expect("b")) << "no more than one";
    std::jthread gnb([&] {
        std::this_thread::sleep_for(20ms);
        EXPECT_TRUE(answers.arrived("a", {{1}, {2}}));
    });
    const auto answer = answers.wait("a", 5s);
    ASSERT_TRUE(answer.has_value());
    EXPECT_EQ(answer->accepted_qfis, std::vector<long>{1});
    ASSERT_TRUE(answers.expect("b"));
    EXPECT_FALSE(answers.wait("b", 1ms).has_value());
    EXPECT_TRUE(answers.expect("c"));

    smf::n16::Sessions sessions;
    EXPECT_FALSE(sessions.put("imsi-1", 5, "x").has_value());
    EXPECT_EQ(sessions.put("imsi-1", 5, "y"), "x");
    sessions.remove("imsi-1", 5, "x"); // no longer the one
    EXPECT_EQ(sessions.put("imsi-1", 5, "z"), "y");
}

TEST(N16, ACauseIsTwoHexadecimalDigits) {
    EXPECT_EQ(smf::n16::sm_cause_text(26), "1A");
    EXPECT_EQ(smf::n16::sm_cause_from("1A"), 26);
    EXPECT_FALSE(smf::n16::sm_cause_from("xx").has_value());
    EXPECT_FALSE(smf::n16::sm_cause_from(std::nullopt).has_value());
}

} // namespace
