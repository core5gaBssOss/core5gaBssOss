// The Service-level-AA container of NAS (TS 24.501 V19.8.0 9.11.2.10) and what an AMF makes of it
// at a registration (TS 23.256 V19.5.0 5.2.2.1). Expected octets are written from the tables.

#include <nlohmann/json.hpp>

#include "../../nfs/amf/src/uuaa.hpp"
#include "../../nfs/smf/src/uuaa.hpp"
#include "uas_core/service_level_aa.hpp"
#include "uas_core/uav_authentication.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using Bytes = std::vector<std::uint8_t>;
using Status = amf::UuaaRecord::Status;

TEST(ServiceLevelAa, ReadsWhatADroneSendsAtRegistration) {
    const Bytes in{0x10, 4,  'u', 'a',  'v', '1',                                // device ID
                   0x20, 10, 4,   3,    'u', 's', 's',  4,   't', 'e', 's', 't', // FQDN
                   0x40, 1,  1,   0x70, 0,   2,   0xAB, 0xCD};                   // UUAA payload
    auto wrong = in;
    const auto aa = uas::decode_service_level_aa(in);
    ASSERT_TRUE(aa.has_value());
    EXPECT_EQ(aa->device_id, "uav1");
    EXPECT_EQ(aa->server_address, "uss.test");
    ASSERT_EQ(aa->payloads.size(), 1U);
    EXPECT_EQ(aa->payloads[0].type, uas::kUuaaPayload);
    EXPECT_EQ(aa->payloads[0].data, (Bytes{0xAB, 0xCD}));
    EXPECT_FALSE(aa->pending);

    for (std::size_t size = 1; size < in.size(); ++size) { // cut anywhere: no crash, no overread
        const auto part = uas::decode_service_level_aa(std::span(in).first(size));
        EXPECT_TRUE(!part.has_value() || part->payloads.empty()) << size;
    }
    wrong[9] = 9; // a label longer than the address
    EXPECT_FALSE(uas::decode_service_level_aa(wrong).has_value());
}

TEST(ServiceLevelAa, TheTypeBelongsToThePayloadBehindIt) {
    const auto aa = uas::decode_service_level_aa(
        Bytes{0x40, 1, 2, 0x70, 0, 1, 7, 0x70, 0, 1, 8, 0x55, 1, 0 /* unknown */, 0xB0});
    ASSERT_TRUE(aa.has_value());
    ASSERT_EQ(aa->payloads.size(), 2U);
    EXPECT_EQ(aa->payloads[0].type, uas::kC2Payload);
    EXPECT_FALSE(aa->payloads[1].type.has_value());
}

TEST(ServiceLevelAa, WritesWhatTheNetworkSends) {
    uas::ServiceLevelAa pending;
    pending.pending = true;
    EXPECT_EQ(uas::encode_service_level_aa(pending), (Bytes{0xA1}));

    uas::ServiceLevelAa result;
    result.device_id = "u2";
    result.result = uas::AaResult::Successful;
    result.payloads.push_back({.type = uas::kUuaaPayload, .data = {9}});
    const Bytes wire{0x10, 2, 'u', '2', 0x30, 1, 0x01, 0x40, 1, 1, 0x70, 0, 1, 9};
    EXPECT_EQ(uas::encode_service_level_aa(result), wire);

    uas::ServiceLevelAa failed;
    failed.result = uas::AaResult::Failed;
    failed.c2_result = uas::AaResult::Failed;
    EXPECT_EQ(uas::encode_service_level_aa(failed), (Bytes{0x30, 1, 0x0A}));
}

TEST(Uuaa, ARegistrationIsAcceptedPendingOrRejected) {
    uas::ServiceLevelAa asked;
    EXPECT_FALSE(amf::decide_uuaa(asked, true, "msisdn-1", std::nullopt).record.has_value());

    asked.device_id = "uav1";
    EXPECT_TRUE(amf::decide_uuaa(asked, false, "msisdn-1", std::nullopt).rejected);

    const auto fresh = amf::decide_uuaa(asked, true, "msisdn-1", std::nullopt);
    ASSERT_TRUE(fresh.record.has_value());
    EXPECT_EQ(fresh.record->status, Status::Pending);
    EXPECT_EQ(fresh.for_accept, (Bytes{0xA1}));

    auto known = *fresh.record;
    known.status = Status::Success;
    const auto again = amf::decide_uuaa(asked, true, "msisdn-1", known);
    EXPECT_FALSE(again.record.has_value());
    EXPECT_EQ(again.for_accept, (Bytes{0x30, 1, 0x01}));

    asked.device_id = "another"; // the result is of the other drone
    EXPECT_TRUE(amf::decide_uuaa(asked, true, "msisdn-1", known).record.has_value());
}

TEST(Uuaa, OnlyASuccessOpensTheAerialServices) {
    amf::UuaaRecord record;
    record.payload = uas::AaPayload{.type = uas::kUuaaPayload, .data = {1, 2, 3}};
    const auto context = [&] { return std::optional<json>(json{{"uuaa", to_json(record)}}); };
    EXPECT_FALSE(amf::may_use_aerial_services(std::nullopt, amf::Access::ThreeGpp));
    EXPECT_FALSE(amf::may_use_aerial_services(json::object(), amf::Access::ThreeGpp));
    EXPECT_FALSE(amf::may_use_aerial_services(context(), amf::Access::ThreeGpp));
    record.status = Status::Failed;
    EXPECT_FALSE(amf::may_use_aerial_services(context(), amf::Access::ThreeGpp));
    record.status = Status::Success;
    EXPECT_TRUE(amf::may_use_aerial_services(context(), amf::Access::ThreeGpp));
    EXPECT_FALSE(amf::may_use_aerial_services(context(), amf::Access::NonThreeGpp));
    const auto kept = amf::uuaa_of(context());
    ASSERT_TRUE(kept.has_value() && kept->payload.has_value());
    EXPECT_EQ(kept->payload->data, record.payload->data);
    EXPECT_EQ(kept->payload->type, record.payload->type);
}

TEST(Uuaa, TheSettingNamesItsServices) {
    EXPECT_FALSE(amf::parse_uuaa({{"enabled", true}}).has_value());
    EXPECT_FALSE(amf::parse_uuaa({{"on_failure", "ignore"}}).has_value());
    const auto settings = amf::parse_uuaa(
        {{"enabled", true},
         {"services",
          json::array({{{"dnn", "uas"}, {"snssai", {{"sst", 1}, {"sd", "000002"}}}}})}});
    ASSERT_TRUE(settings.has_value()) << settings.error();
    const amf::ngap::SNssaiBytes one{.sst = 1, .sd = std::array<std::uint8_t, 3>{0, 0, 1}};
    const amf::ngap::SNssaiBytes two{.sst = 1, .sd = std::array<std::uint8_t, 3>{0, 0, 2}};
    EXPECT_TRUE(amf::is_aerial_service(*settings, "UAS", two));
    EXPECT_FALSE(amf::is_aerial_service(*settings, "uas", one));
    EXPECT_FALSE(amf::is_aerial_service(*settings, "internet", two));
    EXPECT_FALSE(amf::has_aerial_slice(*settings, {one}));
}

TEST(UavNotice, IsReadFromTheYamlsNames) {
    const json body{{"gpsi", "msisdn-1"},
                    {"serviceLevelId", "uav1"},
                    {"notifyCorrId", "c1"},
                    {"notifType", "REVOKE"}};
    const auto notice = uas::parse_uav_notice("application/json", body.dump());
    ASSERT_TRUE(notice.has_value()) << notice.error();
    EXPECT_EQ(notice->what, uas::UavNotice::What::Revoke);
    EXPECT_EQ(notice->notify_corr_id, "c1");
    for (const char* missing : {"gpsi", "serviceLevelId", "notifyCorrId", "notifType"}) {
        auto less = body;
        less.erase(missing);
        EXPECT_FALSE(uas::parse_uav_notice("application/json", less.dump()).has_value()) << missing;
    }
    auto unknown = body;
    unknown["notifType"] = "SOMETHING";
    EXPECT_FALSE(uas::parse_uav_notice("application/json", unknown.dump()).has_value());
}

TEST(SessionUuaa, FindsTheContainerInTheSessionMessages) {
    // Establishment: rates FF FF, 5GSM capability, always-on, 0x55 and then the container.
    const Bytes request{
        0x2E, 5, 1, 0xC1, 0xFF, 0xFF, 0x28, 1, 0, 0xB1, 0x55, 0, 17, 0x72, 0, 2, 7, 8};
    EXPECT_EQ(smf::service_level_aa_of_request(request), (Bytes{7, 8}));
    EXPECT_FALSE(smf::service_level_aa_of_modification(request).has_value());
    // Modification: a cause and the rates are TV here.
    const Bytes change{0x2E, 5, 9, 0xC9, 0x59, 36, 0x13, 0xFF, 0xFF, 0x7A, 0, 1, 0, 0x72, 0, 1, 7};
    EXPECT_EQ(smf::service_level_aa_of_modification(change), (Bytes{7}));
    for (std::size_t size = 0; size < change.size(); ++size) {
        EXPECT_FALSE(smf::service_level_aa_of_modification(
                         {change.begin(), change.begin() + static_cast<std::ptrdiff_t>(size)})
                         .has_value())
            << size;
    }
}

TEST(SessionUuaa, TheUeHearsOfUuaaAndC2Separately) {
    uas::UavLoginStep step;
    step.result = uas::UavLoginResult::Success;
    step.c2_result = uas::AaResult::Failed;
    auto told = smf::result_for_ue(step, /*only_c2=*/false);
    EXPECT_EQ(told.result, uas::AaResult::Successful);
    EXPECT_EQ(told.c2_result, uas::AaResult::Failed);
    step.result = uas::UavLoginResult::NoAnswer;
    told = smf::result_for_ue(step, /*only_c2=*/true);
    EXPECT_EQ(told.result, uas::AaResult::NoInformation);
    EXPECT_EQ(told.c2_result, uas::AaResult::Failed);
}

TEST(SessionUuaa, ItsSettingNamesTheServices) {
    EXPECT_FALSE(smf::parse_uuaa(json::object())->enabled);
    EXPECT_FALSE(smf::parse_uuaa({{"enabled", true}}).has_value()) << "for what?";
    EXPECT_FALSE(smf::parse_uuaa({{"timeout_ms", 0}}).has_value());
    const auto setting = smf::parse_uuaa(
        {{"enabled", true},
         {"services", {{{"dnn", "Drones"}, {"snssai", {{"sst", 1}, {"sd", "00000A"}}}}}}});
    ASSERT_TRUE(setting.has_value());
    EXPECT_TRUE(smf::is_aerial_service(*setting, "drones", {{"sst", 1}, {"sd", "00000a"}}));
    EXPECT_FALSE(smf::is_aerial_service(*setting, "drones", {{"sst", 1}}));
    EXPECT_FALSE(smf::is_aerial_service(*setting, "internet", {{"sst", 1}, {"sd", "00000a"}}));
}

} // namespace
