// ADR-0935: the life of slice subnets of the 5G core, against functions of the test's own that keep
// their attributes as the real ones do (tests/integration/test_slice_management_e2e.cpp has those).

#include "sbi_core/datetime.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "TS28541_SliceNrm.hpp"
#include "core_subnet.hpp"
#include "mns_core/managed_function.hpp"
#include "mns_core/names.hpp"
#include "mns_core/objects.hpp"
#include "mns_core/slice_producer.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;

const std::string kBase = "SubNetwork=core";
const std::string kNssf = kBase + ",ManagedElement=1,NssfFunction=1";
const std::string kNsacf = kBase + ",ManagedElement=1,NsacfFunction=1";
const std::string kAmf = kBase + ",ManagedElement=1,AmfFunction=1";
const json kPlmn{{"mcc", "999"}, {"mnc", "70"}};

json plmn_info(int sst) {
    return {{"plmnId", kPlmn}, {"snssai", {{"sst", sst}}}};
}
json limits(int sst, int ues, int sessions) {
    return {{"SnssaiInfo", {{"plmnInfo", plmn_info(sst)}, {"administrativeState", "UNLOCKED"}}},
            {"isSubjectToNsac", true},
            {"maxNumberofUEs", ues},
            {"maxNumberofPDUSessions", sessions}};
}
json profile(int sst, int ues, int sessions, const char* sharing = "NON_SHARED") {
    return {{"plmnInfoList", json::array({plmn_info(sst)})},
            {"cNSliceSubnetProfile",
             {{"maxNumberofUEs", {{"3GPPNoOfUEs", ues}}},
              {"maxNumberOfPDUSessions", sessions},
              {"resourceSharingLevel", sharing}}}};
}

// The three functions, each with slice 1 from its own configuration.
class Network {
public:
    Network() {
        for (const auto& dn : {kNssf, kNsacf, kAmf}) {
            restart(dn);
        }
    }

    mns::Send send() {
        return [this](const sbi_core::http2::ClientRequest& req)
                   -> tl::expected<sbi_core::http2::ClientResponse, std::string> {
            const std::lock_guard lock(mutex_);
            const std::string root = "https://network/ProvMnS/v19/";
            const auto dn = mns::dn_of_path(req.url.substr(root.size())).value();
            if (down_.contains(dn)) {
                return tl::make_unexpected(std::string("no connection"));
            }
            if (req.method == "PATCH") {
                if (refusing_.contains(dn)) {
                    return sbi_core::http2::ClientResponse{.status = 400, .body = "{}"};
                }
                functions_[dn].merge_patch(json::parse(req.body).at("attributes"));
                ++changes_;
            }
            return sbi_core::http2::ClientResponse{
                .status = 200, .body = mns::representation(dn, functions_[dn]).dump()};
        };
    }
    void restart(const std::string& dn) {
        const std::lock_guard lock(mutex_);
        functions_[dn] = dn == kNsacf ? json{{"nsacfInfoSnssai", json::array({limits(1, 5, 5)})}}
                                      : json{{"pLMNInfoList", json::array({plmn_info(1)})}};
    }
    void set_down(const std::string& dn, bool down) {
        const std::lock_guard lock(mutex_);
        down ? (void)down_.insert(dn) : (void)down_.erase(dn);
    }
    void refuse(const std::string& dn) {
        const std::lock_guard lock(mutex_);
        refusing_.insert(dn);
    }
    json slices(const std::string& dn) {
        const std::lock_guard lock(mutex_);
        return functions_[dn].begin().value();
    }
    int changes() {
        const std::lock_guard lock(mutex_);
        return changes_;
    }

private:
    std::mutex mutex_;
    std::map<std::string, json> functions_;
    std::set<std::string> down_;
    std::set<std::string> refusing_;
    int changes_ = 0;
};

struct Kept final : nf_config::StateMap {
    std::map<std::string, std::string> entries;
    std::mutex mutex;

    void put(const std::string& key, const std::string& value) override {
        const std::lock_guard lock(mutex);
        entries[key] = value;
    }
    void remove(const std::string& key) override {
        const std::lock_guard lock(mutex);
        entries.erase(key);
    }
    std::vector<std::pair<std::string, std::string>> load() override {
        const std::lock_guard lock(mutex);
        return {entries.begin(), entries.end()};
    }
};

nssms::Settings settings(const json& capabilities) {
    json functions = json::array();
    for (const auto& dn : {kNssf, kNsacf, kAmf}) {
        functions.push_back({{"dn", dn}, {"mns_root", "https://network"}});
    }
    return nssms::parse_settings({{"base_dn", kBase},
                                  {"plmn_id", kPlmn},
                                  {"managed_functions", functions},
                                  {"capabilities", capabilities}});
}

class SliceManagement : public ::testing::Test {
protected:
    void SetUp() override { start(); }
    void start() {
        producer_.reset();
        subnets_ = std::make_unique<nssms::CoreSubnets>(
            settings({{"max_ues", 100}, {"max_pdu_sessions", 200}, {"dl_latency_ms", 20}}),
            network_.send(),
            &applied_);
        store_ = std::make_unique<mns::ObjectStore>(kBase, &objects_, "https://manager", nullptr);
        producer_ = std::make_unique<mns::SliceProducer>(
            mns::subnet_names(),
            *store_,
            *subnets_,
            mns::SliceProducer::Settings{.again = 50ms, .longest_reservation = 3600s});
    }

    std::string controller(const std::string& profile_id) {
        for (const auto& dn : store_->of_class("NetworkSliceSubnetController")) {
            if (store_->get(dn)->at("sliceProfileId") == json(profile_id)) {
                return dn;
            }
        }
        return "";
    }
    std::string instance(const std::string& profile_id) {
        return store_->get(controller(profile_id))->at("networkSliceSubnetRef").get<std::string>();
    }
    static bool wait(const std::function<bool()>& good) {
        for (int i = 0; i < 400; ++i) {
            if (good()) {
                return true;
            }
            std::this_thread::sleep_for(10ms);
        }
        return false;
    }
    bool becomes(const std::string& profile_id, const char* status) {
        const auto dn = controller(profile_id);
        return wait([&] {
            return store_->get(dn).value().at("processMonitor").at("status") == json(status);
        });
    }
    std::string allocate(const json& wanted) {
        const auto id = producer_->allocate(wanted);
        EXPECT_TRUE(id.has_value()) << id.error().title;
        return id.value_or("");
    }

    Network network_;
    Kept objects_;
    Kept applied_;
    std::unique_ptr<nssms::CoreSubnets> subnets_;
    std::unique_ptr<mns::ObjectStore> store_;
    std::unique_ptr<mns::SliceProducer> producer_; // last: its thread uses the others
};

TEST(MnsNames, ADnAndItsPath) {
    EXPECT_EQ(mns::dn_of_path("SubNetwork=1/ManagedElement=a.b"),
              "SubNetwork=1,ManagedElement=a.b");
    EXPECT_EQ(mns::path_of(kAmf), "SubNetwork=core/ManagedElement=1/AmfFunction=1");
    for (const char* bad : {"",
                            "SubNetwork",
                            "SubNetwork=",
                            "=1",
                            "A=1//B=2",
                            "A=1/",
                            "A=1,B=2",
                            "A=%2e",
                            "A=1/B=<x>"}) {
        EXPECT_FALSE(mns::dn_of_path(bad).has_value()) << bad;
    }
    EXPECT_EQ(mns::class_of(kAmf), "AmfFunction");
    EXPECT_EQ(mns::id_of(kBase), "core");
    EXPECT_EQ(mns::parent_of(kBase), "");
    EXPECT_EQ(mns::levels_below(kAmf, kBase), 2);
    EXPECT_EQ(mns::levels_below(kBase, kBase), 0);
    EXPECT_EQ(mns::levels_below("SubNetwork=core2", kBase), std::nullopt);
}

TEST(MnsManagedFunction, OnlySnssaisOfItsNetwork) {
    const auto good = mns::snssais_of(
        json::array(
            {plmn_info(1), {{"plmnId", kPlmn}, {"snssai", {{"sst", 1}, {"sd", "0000AB"}}}}}),
        kPlmn,
        "x");
    ASSERT_TRUE(good.has_value());
    EXPECT_EQ(json(*good), json::parse(R"([{"sst":1},{"sst":1,"sd":"0000ab"}])"));
    auto elsewhere = plmn_info(1);
    elsewhere["plmnId"]["mcc"] = "001";
    for (const auto& bad : {json::array(),
                            json::array({elsewhere}),
                            json::array({plmn_info(1), plmn_info(1)}),
                            json::array({plmn_info(256)}),
                            json::array({{{"plmnId", kPlmn}}}),
                            json::array({{{"snssai", {{"sst", 1}, {"sd", "12"}}}}}),
                            json("x")}) {
        const auto result = mns::snssais_of(bad, kPlmn, "x");
        ASSERT_FALSE(result.has_value()) << bad.dump();
        EXPECT_EQ(result.error().status, 400);
        EXPECT_EQ(result.error().bad_attributes, std::vector<std::string>{"#/attributes/x"});
    }
}

TEST_F(SliceManagement, ASubnetIsPutIntoTheFunctionsAndTakenOut) {
    const auto id = allocate(profile(2, 10, 20));
    ASSERT_TRUE(becomes(id, "FINSHED"));
    EXPECT_EQ(network_.slices(kNssf), json::array({plmn_info(1), plmn_info(2)}));
    EXPECT_EQ(network_.slices(kAmf), json::array({plmn_info(1), plmn_info(2)}));
    EXPECT_EQ(network_.slices(kNsacf), json::array({limits(1, 5, 5), limits(2, 10, 20)}));
    EXPECT_EQ(network_.changes(), 3);

    const auto dn = instance(id);
    const auto subnet = store_->get(dn).value();
    EXPECT_EQ(subnet.at("operationalState"), "ENABLED");
    EXPECT_EQ(subnet.at("networkSliceSubnetType"), "CN_SLICESUBNET");
    EXPECT_EQ(subnet.at("managedFunctionRefList"), json({kNssf, kNsacf, kAmf}));
    const auto profiles = subnet.at("sliceProfileList").get<std::vector<sa5_gen::SliceProfile>>();
    ASSERT_EQ(profiles.size(), 1U);
    EXPECT_EQ(profiles[0].sliceProfileId, id);

    EXPECT_FALSE(producer_->deallocate("other", dn).has_value());
    EXPECT_FALSE(producer_->deallocate(id, "SubNetwork=core,NetworkSliceSubnet=x").has_value());
    EXPECT_TRUE(producer_->deallocate(id, dn).has_value());
    EXPECT_FALSE(store_->get(dn).has_value());
    EXPECT_TRUE(wait([&] { return network_.changes() == 6; }));
    EXPECT_EQ(network_.slices(kAmf), json::array({plmn_info(1)}));
    EXPECT_EQ(network_.slices(kNsacf), json::array({limits(1, 5, 5)}));
}

TEST_F(SliceManagement, ASliceThatSomebodyConfiguredIsNotTouched) {
    const auto id = allocate(profile(1, 10, 20));
    ASSERT_TRUE(becomes(id, "FAILED"));
    const auto object = store_->get(controller(id)).value();
    EXPECT_NE(
        object.at("processMonitor").at("resultStateInfo").get<std::string>().find("configured"),
        std::string::npos);
    EXPECT_EQ(object.at("availabilityStatus"), "FAILED");
    EXPECT_EQ(network_.changes(), 0);
    EXPECT_TRUE(store_->of_class("NetworkSliceSubnet").empty());
    // It has no claim any more, and can only be deleted.
    EXPECT_EQ(producer_->change(controller(id), object).error().status, 403);
    EXPECT_TRUE(producer_->remove(controller(id)).has_value());
}

TEST_F(SliceManagement, ARefusedSliceIsTakenBackEverywhere) {
    network_.refuse(kAmf);
    const auto id = allocate(profile(2, 10, 20));
    ASSERT_TRUE(becomes(id, "FAILED"));
    EXPECT_TRUE(wait([&] { return network_.slices(kNssf) == json::array({plmn_info(1)}); }));
    EXPECT_TRUE(wait([&] { return network_.slices(kNsacf).size() == 1; }));
}

TEST_F(SliceManagement, AFunctionThatIsAwayGetsItLater) {
    network_.set_down(kAmf, true);
    const auto id = allocate(profile(2, 10, 20));
    ASSERT_TRUE(wait([&] {
        return store_->get(controller(id))->value("availabilityStatus", "") == "DEPENDENCY";
    }));
    const auto waiting = store_->get(controller(id)).value();
    EXPECT_EQ(waiting.at("processMonitor").at("status"), "RUNNING");
    EXPECT_EQ(waiting.at("processMonitor").at("progressStateInfo"), kAmf + ": no answer");
    network_.set_down(kAmf, false);
    EXPECT_TRUE(becomes(id, "FINSHED"));
    EXPECT_EQ(network_.slices(kAmf).size(), 2U);

    network_.restart(kAmf); // with its own configuration only
    EXPECT_TRUE(wait([&] { return network_.slices(kAmf).size() == 2; }));
}

TEST_F(SliceManagement, AfterARestartTheSlicesAreStillKnown) {
    const auto id = allocate(profile(2, 10, 20));
    ASSERT_TRUE(becomes(id, "FINSHED"));
    const auto dn = instance(id);
    start();
    std::this_thread::sleep_for(150ms);
    EXPECT_TRUE(becomes(id, "FINSHED"));
    EXPECT_EQ(network_.changes(), 3) << "nothing was to be changed";
    EXPECT_TRUE(producer_->deallocate(id, dn).has_value());
    EXPECT_TRUE(wait([&] { return network_.slices(kNssf).size() == 1; }));
}

TEST_F(SliceManagement, SharedProfilesAreOneSubnetWithTheSum) {
    const auto first = allocate(profile(2, 10, 20, "SHARED"));
    const auto second = allocate(profile(2, 5, 6, "SHARED"));
    EXPECT_EQ(instance(first), instance(second));
    ASSERT_TRUE(becomes(second, "FINSHED"));
    EXPECT_TRUE(wait([&] { return network_.slices(kNsacf).at(1) == limits(2, 15, 26); }));
    EXPECT_EQ(producer_->allocate(profile(2, 1, 1)).error().reason, "INFEASIBLE");

    // A change of one, and a lock: its requirements are suspended.
    auto wanted = store_->get(controller(first)).value();
    wanted["inputSliceProfile"] = profile(2, 20, 20, "SHARED");
    ASSERT_TRUE(producer_->change(controller(first), wanted).has_value());
    EXPECT_TRUE(wait([&] { return network_.slices(kNsacf).at(1) == limits(2, 25, 26); }));
    wanted["inputSliceProfile"] = profile(3, 20, 20, "SHARED");
    EXPECT_EQ(producer_->change(controller(first), wanted).error().reason, "ATTRIBUTE_INVARIANT");
    wanted["inputSliceProfile"] = profile(2, 20, 20, "SHARED");
    wanted["administrativeState"] = "LOCKED";
    ASSERT_TRUE(producer_->change(controller(first), wanted).has_value());
    EXPECT_TRUE(wait([&] { return network_.slices(kNsacf).at(1) == limits(2, 5, 6); }));

    // The whole subnet locked: it is out of the network, and comes back.
    ASSERT_TRUE(
        producer_->change(instance(first), {{"administrativeState", "LOCKED"}}).has_value());
    EXPECT_TRUE(wait([&] { return network_.slices(kAmf).size() == 1; }));
    ASSERT_TRUE(
        producer_->change(instance(first), {{"administrativeState", "UNLOCKED"}}).has_value());
    EXPECT_TRUE(wait([&] { return network_.slices(kAmf).size() == 2; }));

    ASSERT_TRUE(producer_->deallocate(first, instance(first)).has_value());
    EXPECT_EQ(store_->get(instance(second))->at("sliceProfileList").size(), 1U);
}

TEST_F(SliceManagement, WhatCannotBePromisedIsRefused) {
    const auto why = [&](const json& change) {
        auto wanted = profile(2, 10, 20);
        wanted.merge_patch(change);
        const auto result = producer_->allocate(wanted);
        return result.has_value() ? std::string("taken") : result.error().title;
    };
    const auto core = [&](const json& change) { return why({{"cNSliceSubnetProfile", change}}); };
    EXPECT_NE(core({{"maxNumberofUEs", {{"non3GPPNoOfUEs", 91}}}}).find("no room"),
              std::string::npos);
    EXPECT_NE(core({{"dLLatency", 5}}).find("dLLatency"), std::string::npos);
    EXPECT_NE(core({{"uLLatency", 50}}).find("uLLatency"), std::string::npos); // not told
    EXPECT_NE(core({{"survivalTime", 5}}).find("survivalTime"), std::string::npos);
    EXPECT_NE(core({{"maxNumberofUEs", nullptr}}).find("needs maxNumberofUEs"), std::string::npos);
    EXPECT_NE(core({{"dLThptPerSliceSubnet", {{"guaThpt", 1.0}}}}).find("above"),
              std::string::npos);
    EXPECT_NE(why({{"rANSliceSubnetProfile", json::object()}}).find("5G core only"),
              std::string::npos);
    EXPECT_NE(why({{"plmnInfoList", nullptr}}).find("plmnInfoList"), std::string::npos);
    EXPECT_NE(core({{"maxNumberOfPDUSessions", "many"}}).find("sliceProfile"), std::string::npos);
    EXPECT_EQ(core({{"dLLatency", 20}}), "taken");
}

TEST_F(SliceManagement, AReservationKeepsTheRoomForItsProfile) {
    const std::string job_class = "FeasibilityCheckAndReservationJob";
    const auto job = [&](const json& wanted, bool reserve, std::chrono::milliseconds time) {
        return producer_
            ->create(kBase,
                     job_class,
                     std::nullopt,
                     {{"profile", wanted},
                      {"resourceReservation", reserve},
                      {"requestedReservationExpiration",
                       {{"endTime",
                         sbi_core::format_rfc3339(std::chrono::system_clock::now() + time)}}}})
            .value();
    };
    const auto get = [&](const std::string& dn) { return producer_->attributes(dn).value(); };
    const auto kept = job(profile(2, 80, 80), true, 60s);
    EXPECT_EQ(get(kept).at("feasibilityResult"), "FEASIBLE");
    EXPECT_EQ(get(kept).at("resourceReservationStatus"), "RESERVED");
    const auto too_much = job(profile(3, 30, 30), true, 60s);
    EXPECT_EQ(get(too_much).at("feasibilityResult"), "INFEASIBLE");
    EXPECT_EQ(get(too_much).at("resourceReservationStatus"), "UNRESERVED");
    EXPECT_TRUE(get(too_much).contains("reservationFailureReason"));
    EXPECT_FALSE(producer_->allocate(profile(3, 30, 30)).has_value());
    EXPECT_FALSE(producer_->allocate(profile(2, 80, 80)).has_value()) << "without the job's ID";

    const auto checked = get(kept).at("profile");
    EXPECT_EQ(allocate(checked), checked.at("sliceProfileId").get<std::string>());
    EXPECT_EQ(get(kept).at("resourceReservationStatus"), "USED");
    EXPECT_TRUE(producer_->remove(kept).has_value());

    const auto brief = job(profile(4, 20, 20), true, 1500ms);
    EXPECT_FALSE(producer_->allocate(profile(5, 20, 20)).has_value());
    EXPECT_TRUE(
        wait([&] { return get(brief).at("resourceReservationStatus") == json("UNRESERVED"); }));
    EXPECT_TRUE(producer_->allocate(profile(5, 20, 20)).has_value());
}

TEST_F(SliceManagement, AConsumerCreatesAndDeletesOnlyWhatItMay) {
    const auto reason = [&](const std::string& parent, const char* object_class) {
        return producer_->create(parent, object_class, "x", json::object()).error().reason;
    };
    EXPECT_EQ(reason(kBase, "NetworkSliceSubnet"), "OBJECT_CREATION_NOT_ALLOWED");
    EXPECT_EQ(reason("SubNetwork=other", "NetworkSliceSubnetController"),
              "NEW_OBJECTS_PARENT_NOT_FOUND");
    EXPECT_EQ(reason(kBase, "NetworkSliceSubnetController"), "NEW_OBJECT_ATTRIBUTE_VALUE_MISSING");
    EXPECT_EQ(producer_->remove(kBase).error().reason, "OBJECT_DELETION_NOT_ALLOWED");
    EXPECT_FALSE(producer_->writable("AmfFunction").has_value());
}

TEST(SliceManagementSettings, AreChecked) {
    const json good{
        {"base_dn", kBase},
        {"plmn_id", kPlmn},
        {"managed_functions", json::array({{{"dn", kAmf}, {"mns_root", "https://a"}}})}};
    EXPECT_NO_THROW(nssms::parse_settings(good));
    for (const auto& change :
         {json{{"base_dn", "core"}},
          json{{"plmn_id", nullptr}},
          json{{"managed_functions", json::array()}},
          json{{"managed_functions",
                json::array({{{"dn", kBase + ",SmfFunction=1"}, {"mns_root", "https://a"}}})}},
          json{{"managed_functions", json::array({{{"dn", kAmf}, {"mns_root", "http://a"}}})}},
          json{{"capabilities", {{"max_users", 1}}}}}) {
        auto bad = good;
        bad.merge_patch(change);
        EXPECT_THROW(nssms::parse_settings(bad), std::invalid_argument) << change.dump();
    }
    EXPECT_THROW(mns::parse_management(
                     {{"function_dn", kAmf}, {"manager_certificate_names", json::array({"m"})}},
                     "NssfFunction"),
                 std::invalid_argument);
}

} // namespace
