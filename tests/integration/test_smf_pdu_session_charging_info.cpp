// ADR-0753: the SMF sends the PDU session's DNN and S-NSSAI to the CHF on N40
// (ChargingDataRequest.pDUSessionChargingInformation.pduSessionInformation, TS 32.291; TS 32.255
// table 6.2.1.2.1), so a DNN- or slice-scoped price can match.
//
// Found by the v0.3.0 qualification run (ADR-0744): the SMF left pDUSessionChargingInformation
// unset, so no dnnId or sNSSAI reached the CHF and every price scoped on them was skipped.
// These tests build the field from an SM context shaped exactly as the SMF stores it at
// CreateSMContext, serialise a ChargingDataRequest the way the SMF sends it, parse it back the way
// the CHF receives it, and apply the CHF's own chargingScope matcher.

#include <nlohmann/json.hpp>

#include "../../nfs/smf/src/pdu_session_charging_info.hpp"
#include "charging_engine.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

// The fields of the SM context the SMF stores at CreateSMContext (nfs/smf/src/main.cpp).
json sm_context(const std::string& dnn) {
    return json{{"supi", "imsi-999700000000001"},
                {"pduSessionId", 2},
                {"dnn", dnn},
                {"sNssai", json{{"sst", 1}, {"sd", "000001"}}}};
}

// A ChargingDataRequest as the SMF sends it, as JSON on the wire.
json charging_request_on_the_wire(const json& context) {
    sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging request{};
    request.subscriberIdentifier = context.at("supi").get<std::string>();
    request.pDUSessionChargingInformation = smf::pdu_session_charging_information_from(context);
    return json(request);
}

// The attributes the CHF scopes prices on, read from the received request the way
// collect_charging_attributes does (dnnId and sNSSAI from pduSessionInformation).
json chf_attributes(const json& wire) {
    const auto request = wire.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>();
    json attributes = json::object();
    if (request.pDUSessionChargingInformation.has_value() &&
        request.pDUSessionChargingInformation->pduSessionInformation.has_value()) {
        const auto& pdu = *request.pDUSessionChargingInformation->pduSessionInformation;
        attributes["dnnId"] = pdu.dnnId;
        if (pdu.networkSlicingInfo.has_value()) {
            attributes["sNSSAI"] = json(pdu.networkSlicingInfo->sNSSAI);
        }
    }
    return attributes;
}

} // namespace

TEST(SmfPduSessionChargingInfo, TheRequestCarriesTheSessionsDnnAndSliceUnderTheYamlNames) {
    const auto wire = charging_request_on_the_wire(sm_context("ims"));

    ASSERT_TRUE(wire.contains("pDUSessionChargingInformation"));
    const auto& pdu = wire.at("pDUSessionChargingInformation").at("pduSessionInformation");
    EXPECT_EQ(pdu.at("pduSessionID"), 2);
    EXPECT_EQ(pdu.at("dnnId"), "ims");
    EXPECT_EQ(pdu.at("networkSlicingInfo").at("sNSSAI"), (json{{"sst", 1}, {"sd", "000001"}}));
}

TEST(SmfPduSessionChargingInfo, ADnnScopedPriceMatchesOnlyItsOwnDnn) {
    const json ims_scope = {{"dnnId", "ims"}};
    const json internet_scope = {{"dnnId", "internet"}};

    const auto ims = chf_attributes(charging_request_on_the_wire(sm_context("ims")));
    EXPECT_TRUE(chf::charging_scope_matches(ims_scope, ims));
    EXPECT_FALSE(chf::charging_scope_matches(internet_scope, ims));

    const auto internet = chf_attributes(charging_request_on_the_wire(sm_context("internet")));
    EXPECT_TRUE(chf::charging_scope_matches(internet_scope, internet));
    EXPECT_FALSE(chf::charging_scope_matches(ims_scope, internet));
}

TEST(SmfPduSessionChargingInfo, ASliceScopedPriceMatchesTheSessionsSlice) {
    const auto attributes = chf_attributes(charging_request_on_the_wire(sm_context("internet")));
    EXPECT_TRUE(chf::charging_scope_matches(json{{"sNSSAI", json{{"sst", 1}, {"sd", "000001"}}}},
                                            attributes));
    EXPECT_FALSE(chf::charging_scope_matches(json{{"sNSSAI", json{{"sst", 2}, {"sd", "000002"}}}},
                                             attributes));
}

TEST(SmfPduSessionChargingInfo, ASessionWithoutASliceStillCarriesItsDnn) {
    json context = sm_context("internet");
    context.erase("sNssai");
    const auto info = smf::pdu_session_charging_information_from(context);
    ASSERT_TRUE(info.has_value());
    ASSERT_TRUE(info->pduSessionInformation.has_value());
    EXPECT_EQ(info->pduSessionInformation->dnnId, "internet");
    EXPECT_FALSE(info->pduSessionInformation->networkSlicingInfo.has_value());
}

TEST(SmfPduSessionChargingInfo, NothingIsInventedWhenTheContextLacksTheRequiredFields) {
    // pduSessionID and dnnId are PDUSessionInformation's `required` properties in the YAML.
    json no_dnn = sm_context("ims");
    no_dnn.erase("dnn");
    EXPECT_FALSE(smf::pdu_session_charging_information_from(no_dnn).has_value());

    json no_id = sm_context("ims");
    no_id.erase("pduSessionId");
    EXPECT_FALSE(smf::pdu_session_charging_information_from(no_id).has_value());
}

// ADR-0851
TEST(SmfPduSessionChargingInfo, TheNetworksAndTheRadioAreSentWhenKnownAndLeftOutWhenNot) {
    auto context = sm_context("internet");
    const auto without = charging_request_on_the_wire(context)
                             .at("pDUSessionChargingInformation")
                             .at("pduSessionInformation");
    for (const char* name : {"servingCNPlmnId", "hPlmnId", "ratType"}) {
        EXPECT_FALSE(without.contains(name)) << name;
    }
    context["servingNetwork"] = {{"mcc", "001"}, {"mnc", "01"}};
    context["hPlmnId"] = {{"mcc", "999"}, {"mnc", "70"}};
    context["ratType"] = "NR";
    const auto pdu = charging_request_on_the_wire(context)
                         .at("pDUSessionChargingInformation")
                         .at("pduSessionInformation");
    EXPECT_EQ(pdu.at("servingCNPlmnId"), context["servingNetwork"]);
    EXPECT_EQ(pdu.at("hPlmnId"), context["hPlmnId"]);
    EXPECT_EQ(pdu.at("ratType"), "NR");
}

// ADR-1004: servers for vehicles and drones know a UE by its GPSI, and tell the CHF facts by it.
TEST(SmfPduSessionChargingInfo, TheNumberOfTheSubscriberIsSentWhenTheAmfNamedIt) {
    auto context = sm_context("internet");
    EXPECT_FALSE(charging_request_on_the_wire(context)
                     .at("pDUSessionChargingInformation")
                     .contains("userInformation"));
    context["gpsi"] = "msisdn-99970000001";
    EXPECT_EQ(charging_request_on_the_wire(context)
                  .at("pDUSessionChargingInformation")
                  .at("userInformation"),
              (json{{"servedGPSI", "msisdn-99970000001"}}));
}

TEST(SmfPduSessionChargingInfo, TheHomeNetworkIsTheLongestConfiguredMatchOrUnknown) {
    const json plmns = json::array({{{"mcc", "310"}, {"mnc", "26"}},
                                    {{"mcc", "310"}, {"mnc", "260"}},
                                    {{"mcc", "999"}, {"mnc", "70"}}});
    EXPECT_EQ(smf::home_plmn_of("imsi-310260123456789", plmns), plmns[1]);
    EXPECT_EQ(smf::home_plmn_of("imsi-310261234567890", plmns), plmns[0]);
    EXPECT_FALSE(smf::home_plmn_of("imsi-001010000000001", plmns).has_value());
    EXPECT_FALSE(smf::home_plmn_of("nai-user@example.com", plmns).has_value());
    EXPECT_FALSE(smf::home_plmn_of("imsi-999700000000001", json::array()).has_value());
}
