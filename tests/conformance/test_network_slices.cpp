// ADR-0936: a ServiceProfile becomes the core's SliceProfile, and a TMF640 Service becomes a
// ServiceProfile. The whole way is in tests/integration/test_slice_management_e2e.cpp.

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "end_to_end_slices.hpp"
#include "mns_core/names.hpp"
#include "slice_service.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

const json kPlmn{{"mcc", "999"}, {"mnc", "70"}};
const json kList = json::array({{{"plmnId", kPlmn}, {"snssai", {{"sst", 1}, {"sd", "00000A"}}}}});

json config() {
    return {{"base_dn", "SubNetwork=operator"},
            {"plmn_id", kPlmn},
            {"core_subnet_manager", {{"mns_root", "https://core"}, {"base_dn", "SubNetwork=core"}}},
            {"radio_and_transport", {{"dl_latency_ms", 15}}}};
}

// The core's slice manager: objects by DN, as they were put.
class Core {
public:
    mns::Send send() {
        return [this](const sbi_core::http2::ClientRequest& req)
                   -> tl::expected<sbi_core::http2::ClientResponse, std::string> {
            if (down) {
                return tl::make_unexpected("down");
            }
            const auto dn =
                mns::dn_of_path(req.url.substr(std::string("https://core/ProvMnS/v19/").size()))
                    .value();
            sbi_core::http2::ClientResponse resp;
            resp.status = 200;
            if (req.method == "DELETE") {
                resp.status = objects.erase(dn) == 1 ? 204 : 404;
                return resp;
            }
            if (req.method == "GET" && !objects.contains(dn)) {
                resp.status = 404;
                resp.body = R"({"type":"IE_NOT_FOUND"})";
                return resp;
            }
            if (req.method != "GET") {
                auto& object = objects[dn];
                object.merge_patch(json::parse(req.body).at("attributes"));
                if (mns::class_of(dn) == "FeasibilityCheckAndReservationJob") {
                    ++jobs;
                    object["feasibilityResult"] = feasible ? "FEASIBLE" : "INFEASIBLE";
                    object["inFeasibleReason"] = "too much";
                } else {
                    object["processMonitor"] = {{"status", status}, {"resultStateInfo", "why"}};
                    object["operationalState"] = "ENABLED";
                    object["networkSliceSubnetRef"] = "SubNetwork=core,NetworkSliceSubnet=1";
                    ++changes;
                }
            }
            resp.body = json{{"attributes", objects.at(dn)}}.dump();
            return resp;
        };
    }
    std::map<std::string, json> objects;
    std::string status = "FINSHED";
    bool feasible = true;
    bool down = false;
    int jobs = 0;
    int changes = 0;
};

const std::string kController = "SubNetwork=core,NetworkSliceSubnetController=";

json service_profile(const char* id = nullptr, const char* sharing = "NON_SHARED") {
    json out{{"plmnInfoList", kList},
             {"maxNumberofUEs", {{"3GPPNoOfUEs", 10}}},
             {"maxNumberofPDUSessions", {{"nOofPDUSessions", 20}}},
             {"networkSliceSharingIndicator", sharing}};
    if (id != nullptr) {
        out["serviceProfileId"] = id;
    }
    return out;
}

TEST(NetworkSlices, TheCorePartOfAServiceProfile) {
    const auto settings = nsms::parse_settings(config());
    auto profile = service_profile("a");
    profile["sst"] = 1;
    profile["dLLatency"] = 40;
    profile["dLThptPerSlice"] = {{"servAttrCom", {{"exposure", "API"}}}, {"maxThpt", 5}};
    EXPECT_EQ(nsms::slice_profile_of(settings, profile).value(),
              (json{{"plmnInfoList", kList},
                    {"cNSliceSubnetProfile",
                     {{"maxNumberofUEs", {{"3GPPNoOfUEs", 10}}},
                      {"maxNumberOfPDUSessions", 20},
                      {"resourceSharingLevel", "NON_SHARED"},
                      {"dLLatency", 25.0},
                      {"dLThptPerSliceSubnet", {{"maxThpt", 5}}}}}}));
    for (const auto& change : {json{{"dLLatency", 15}},    // nothing left for the core
                               json{{"uLLatency", 40}},    // the others' part is not known
                               json{{"availability", 99}}, // nobody promises it
                               json{{"coverageArea", json::array()}}}) {
        auto other = service_profile();
        other.update(change);
        EXPECT_FALSE(nsms::slice_profile_of(settings, other).has_value()) << change;
    }
}

TEST(NetworkSlices, AProfileIsKnownByItsSlices) {
    Core core;
    const nsms::EndToEndSlices slices(nsms::parse_settings(config()), core.send(), nullptr);
    EXPECT_EQ(slices.key_of(service_profile()).value(), "1-00000a");
    auto wrong = service_profile();
    wrong["sst"] = 2;
    EXPECT_FALSE(slices.key_of(wrong).has_value());
    wrong = service_profile();
    wrong["maxNumberofUEs"] = "ten";
    EXPECT_FALSE(slices.key_of(wrong).has_value());
    EXPECT_FALSE(slices.key_of(json::object()).has_value());
}

TEST(NetworkSlices, TheCoreSaysWhatIsFeasible) {
    Core core;
    const nsms::EndToEndSlices slices(nsms::parse_settings(config()), core.send(), nullptr);
    EXPECT_FALSE(slices.infeasible(service_profile(), {}).has_value());
    EXPECT_EQ(core.jobs, 1);
    EXPECT_TRUE(core.objects.empty()) << "the job is not left there";
    core.feasible = false;
    EXPECT_EQ(slices.infeasible(service_profile(), {}).value(), "too much");
    core.feasible = true;
    EXPECT_TRUE(slices.infeasible(service_profile(), {service_profile("b")}).has_value());
    EXPECT_FALSE(
        slices.infeasible(service_profile(nullptr, "SHARED"), {service_profile("b", "SHARED")})
            .has_value());
    core.down = true;
    EXPECT_TRUE(slices.infeasible(service_profile(), {}).has_value());
}

TEST(NetworkSlices, EachServiceProfileHasAControllerAtTheCore) {
    using State = mns::Outcome::State;
    Core core;
    nsms::EndToEndSlices slices(nsms::parse_settings(config()), core.send(), nullptr);
    const mns::SliceInstance both{
        .dn = "SubNetwork=operator,NetworkSlice=1",
        .key = "1-00000a",
        .profiles = {service_profile("a", "SHARED"), service_profile("b", "SHARED")}};
    auto out = slices.apply({both}).at(both.dn);
    EXPECT_EQ(out.state, State::Done) << out.info;
    EXPECT_EQ(out.attributes.at("networkSliceSubnetRef"), "SubNetwork=core,NetworkSliceSubnet=1");
    EXPECT_EQ(core.objects.size(), 2U);
    (void)slices.apply({both});
    EXPECT_EQ(core.changes, 2) << "what is right stays";

    // A change that the consumer asks for is made at the core at once.
    auto bigger = service_profile("a", "SHARED");
    bigger["maxNumberofUEs"]["3GPPNoOfUEs"] = 11;
    EXPECT_FALSE(slices.infeasible(bigger, {}).has_value());
    EXPECT_EQ(core.changes, 3);
    EXPECT_EQ(core.jobs, 0);
    EXPECT_FALSE(slices.infeasible(service_profile("a", "SHARED"), {}).has_value());
    core.changes = 2;

    // A change; one that fails does not end the other; both do.
    auto changed = both;
    changed.profiles[0]["maxNumberofPDUSessions"]["nOofPDUSessions"] = 30;
    EXPECT_EQ(slices.apply({changed}).at(both.dn).state, State::Waiting);
    EXPECT_EQ(slices.apply({changed}).at(both.dn).state, State::Done);
    EXPECT_EQ(core.changes, 3);
    core.objects.at(kController + "a")["processMonitor"]["status"] = "FAILED";
    EXPECT_EQ(slices.apply({changed}).at(both.dn).state, State::Waiting);
    core.objects.at(kController + "b")["processMonitor"]["status"] = "FAILED";
    EXPECT_EQ(slices.apply({changed}).at(both.dn).state, State::Failed);

    // Somebody else's stays; what cannot be given back is tried again.
    core.objects[kController + "other"] = json::object();
    core.down = true;
    EXPECT_TRUE(slices.apply({}).empty());
    core.down = false;
    EXPECT_TRUE(slices.apply({}).empty());
    EXPECT_EQ(core.objects.size(), 1U);
    EXPECT_TRUE(core.objects.contains(kController + "other"));
}

TEST(NetworkSlices, SettingsAreChecked) {
    for (const auto& change : {json{{"base_dn", "operator"}},
                               json{{"plmn_id", nullptr}},
                               json{{"core_subnet_manager", {{"mns_root", "http://core"}}}},
                               json{{"core_subnet_manager", {{"base_dn", ""}}}},
                               json{{"radio_and_transport", {{"dl_latency_ms", -1}}}},
                               json{{"radio_and_transport", {{"latency", 1}}}}}) {
        auto bad = config();
        bad.merge_patch(change);
        EXPECT_THROW(nsms::parse_settings(bad), std::invalid_argument) << change;
    }
    using provisioning::tmf640::parse_slice_settings;
    EXPECT_FALSE(parse_slice_settings(json::object()).has_value());
    const json good{{"service_specification_id", "s"},
                    {"mns_root", "https://nsms"},
                    {"base_dn", "SubNetwork=operator"}};
    EXPECT_EQ(parse_slice_settings({{"network_slices", good}})->activation,
              std::chrono::seconds(10));
    for (const char* missing : {"service_specification_id", "mns_root", "base_dn"}) {
        auto bad = good;
        bad.erase(missing);
        EXPECT_THROW(parse_slice_settings({{"network_slices", bad}}), std::invalid_argument);
    }
}

TEST(NetworkSlices, TheCharacteristicsOfAServiceAreItsProfile) {
    using provisioning::tmf640::service_profile_of;
    const auto service = [](const std::vector<std::pair<std::string, json>>& characteristics) {
        json list = json::array();
        for (const auto& [name, value] : characteristics) {
            list.push_back({{"name", name}, {"value", value}});
        }
        return json{{"serviceCharacteristic", list}};
    };
    using Pairs = std::vector<std::pair<std::string, json>>;
    EXPECT_EQ(
        service_profile_of(service(Pairs{{"plmnInfoList", kList}, {"dLLatency", 40}})).value(),
        (json{{"plmnInfoList", kList}, {"dLLatency", 40}}));
    for (const auto& bad : {Pairs{{"dLLatency", 40}},
                            Pairs{{"plmnInfoList", kList}, {"serviceProfileId", "x"}},
                            Pairs{{"plmnInfoList", kList}, {"sst", 1}, {"sst", 2}}}) {
        EXPECT_EQ(service_profile_of(service(bad)).error().status, 400);
    }
}

} // namespace
