// ADR-1090, step C: names for areas, reports of places, who is near, the places of the past and the
// events of places. First the rules, then the real seal with the real nrf and nef; the phones move
// in a scripted UDM.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/uri.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "enabler_peers.hpp"
#include "events.hpp"
#include "groups.hpp"
#include "place_history.hpp"
#include "place_reports.hpp"
#include "places.hpp"
#include "seal_testing.hpp"
#include "service_areas.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "val_services.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace seal_testing;
using namespace std::chrono_literals;
using seal::Clock;

const std::string kAnn = "msisdn-9997000001";
const std::string kBus = "msisdn-9997000002";

json circle(double latitude, double metres) {
    return {{"shape", "POINT_UNCERTAINTY_CIRCLE"},
            {"point", {{"lat", latitude}, {"lon", 55.0}}},
            {"uncertainty", metres}};
}
json area(const std::string& id, double latitude, double metres) {
    return {{"valSvcAreaId", id},
            {"locations", {{{"geographicAreas", {circle(latitude, metres)}}}}}};
}
json at_cell(const std::string& cell) { // LocationInfo
    return {{"userLocation", nf_test::in_cell(cell)}};
}
json services_with_phones(const std::string& company, const std::string& city) {
    auto out = services_setting(company, city);
    out[0]["users"][0]["gpsi"] = kAnn;
    out[0]["users"][1]["gpsi"] = kBus;
    return out;
}
const json kBusTarget{{"valUeId", "bus-2"}};

// The depot is the cell 10, the market is the cell 20, 1,001 m to the north.
class SealPlaces : public ::testing::Test {
protected:
    SealPlaces() {
        EXPECT_TRUE(
            areas_.configure(company_, json::array({area("depot", 25.0, 500)})).has_value());
        events_.emplace(kept_events_,
                        mailbox_,
                        groups_,
                        seal::Events::Places{.book = book_, .areas = areas_, .cells = cells_},
                        [this](const auto&, const std::string& uri, const json& news) {
                            return subscriber_.take(uri, news);
                        });
    }
    void moves(const std::string& gpsi, const std::string& cell) {
        if (book_.set(gpsi, at_cell(cell), now_)) {
            events_->moved(services_, gpsi, *book_.of(gpsi));
        }
    }
    static json wanted(json event) {
        return {{"subscriberId", "company"},
                {"eventSubs", {std::move(event)}},
                {"eventReq", json::object()},
                {"notificationDestination", "https://company/news"}};
    }

    const seal::ValServices services_ =
        *seal::parse_val_services(services_with_phones("company", "city"));
    const seal::Cells cells_ = *ue_tracking::parse_cells(nf_test::kCells);
    const seal::Mailbox::Settings mailbox_{
        .most = 5, .longest = 1h, .most_waiting = 100, .again = 50ms};
    const seal::ServiceAreas::Caller company_{.id = "company", .is_application = true};
    Clock::time_point now_ = Clock::now();
    Memory memory_, kept_events_, kept_areas_, kept_subscriptions_, kept_reports_, kept_history_;
    Subscriber subscriber_;
    seal::PlaceBook book_;
    seal::Groups groups_{memory_, 10, nullptr, "lan.example"};
    std::vector<json> area_news_;
    std::mutex mutex_;
    seal::ServiceAreas areas_{kept_areas_,
                              3,
                              kept_subscriptions_,
                              mailbox_,
                              [this](const auto&, const auto&, const json& news) {
                                  const std::lock_guard lock(mutex_);
                                  area_news_.push_back(news);
                                  return true;
                              }};
    std::optional<seal::Events> events_;
};

TEST_F(SealPlaces, AnAreaBelongsToWhoNamedIt) {
    const seal::ServiceAreas::Caller city{.id = "city", .is_application = true};
    EXPECT_EQ(areas_.configure({.id = "stranger"}, json::array({area("x", 25, 5)})).error().status,
              403);
    EXPECT_EQ(areas_.configure(city, json::array({area("depot", 26, 5)})).error().status, 403);
    EXPECT_EQ(*areas_.configure(city, json::array({area("depot", 26, 5), area("park", 26, 5)})),
              json({"park"}))
        << "only what was handled";
    EXPECT_EQ(areas_.update(city, json::array({area("lake", 26, 5)})).error().status, 404);
    auto cells = area("cells", 25, 5);
    cells["locations"][0] = {{"nwAreaInfo", json::object()}};
    EXPECT_EQ(areas_.configure(city, json::array({cells})).error().status, 400);
    EXPECT_EQ(areas_.list(city, {})->size(), 1U);
    EXPECT_EQ(areas_.list({.id = "other", .is_seal = true}, {})->size(), 2U);
    EXPECT_EQ(areas_.configure(city, json::array({area("a", 1, 1), area("b", 1, 1)})), json({"a"}))
        << "three are the most";
    const seal::ServiceAreas again(
        kept_areas_, 3, memory_, mailbox_, [](const auto&, const auto&, const auto&) {
            return true;
        });
    EXPECT_TRUE(again.find("company", "depot").has_value()) << "it outlives a restart";
}

TEST_F(SealPlaces, AnotherServerHearsOfAChangedArea) {
    json content{{"events",
                  {{{"event", "UPDATE"}, {"valSvcAreaIds", {"depot"}}},
                   {{"event", "DELETE"}, {"valSvcAreaIds", {"depot"}}}}},
                 {"notifUri", "https://seal/areas"}};
    const seal::ServiceAreas::Caller other{.id = "other", .is_seal = true};
    auto unknown = content;
    unknown["events"][0]["valSvcAreaIds"] = {"moon"};
    EXPECT_EQ(areas_.subscribe(other, unknown).error().status, 404);
    ASSERT_TRUE(areas_.subscribe(other, content).has_value());
    EXPECT_EQ(content.at("subscDur"), 3599) << "until then";
    const auto depot = area("depot", 25.0, 900);
    ASSERT_TRUE(areas_.update(company_, json::array({depot})).has_value());
    ASSERT_TRUE(areas_.update(company_, json::array({depot})).has_value()); // nothing new
    ASSERT_TRUE(areas_.remove(company_, json::array({depot})).has_value());
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            const std::lock_guard lock(mutex_);
            return !area_news_.empty() &&
                   area_news_.back().at("valSvcAreaConts").back().at("event") == "DELETE";
        },
        5s));
    const std::lock_guard lock(mutex_);
    json all = json::array();
    for (const auto& news : area_news_) {
        for (const auto& one : news.at("valSvcAreaConts")) {
            all.push_back(one);
        }
    }
    EXPECT_EQ(all,
              json({{{"event", "UPDATE"}, {"valSvcAreas", {depot}}},
                    {{"event", "DELETE"}, {"valSvcAreaIds", {"depot"}}}}));
}

TEST_F(SealPlaces, HowFarAPlaceIsFromAnArea) {
    const json square{{{"geographicAreas",
                        {{{"shape", "POLYGON"},
                          {"pointList",
                           {{{"lat", 25.005}, {"lon", 54.99}},
                            {{"lat", 25.005}, {"lon", 55.01}},
                            {{"lat", 25.015}, {"lon", 55.01}},
                            {{"lat", 25.015}, {"lon", 54.99}}}}}}}}};
    EXPECT_NEAR(*seal::metres_to(square, at_cell("000000010"), cells_), 556, 1);
    EXPECT_EQ(*seal::metres_to(square, at_cell("000000020"), cells_), 0);
    const auto depot = *areas_.find("company", "depot");
    EXPECT_NEAR(*seal::metres_to(depot, at_cell("000000020"), cells_), 501, 1);
    EXPECT_FALSE(seal::metres_to(depot, at_cell("000000099"), cells_).has_value());
    EXPECT_TRUE(seal::unusable_shape({{"shape", "POINT"}, {"point", json::object()}}).has_value());
}

// 7.1.1.4.2.4: with each condition, and not more often than wanted.
TEST_F(SealPlaces, WhenAPlaceIsReported) {
    const auto reported = [&](const json& criteria, bool has_area, std::chrono::seconds gap) {
        const auto trigger = *seal::Trigger::parse(criteria, has_area, gap);
        seal::Trigger::Past past;
        const auto depot = *areas_.find("company", "depot");
        std::string out;
        auto now = now_;
        for (const char* cell :
             {"000000010", "000000010", "000000020", "000000030", "000000010", "000000010"}) {
            const auto place = at_cell(cell);
            const bool due =
                trigger.due(past, place, seal::inside(depot, place, cells_), cells_, now);
            if (due) {
                seal::Trigger::done(past, now);
            }
            out += due ? 'x' : '-';
            now += 10s;
        }
        return out;
    };
    const json cell{{"reportingMode", "ON_EVENT_DETECTION"}, {"locChgCond", "CELL"}};
    EXPECT_EQ(reported(nullptr, false, 0s), "--xxx-") << "each new place";
    EXPECT_EQ(reported(cell, false, 0s), "--xxx-");
    EXPECT_EQ(reported(cell, false, 20s), "--x-x-");
    EXPECT_EQ(reported(cell, true, 0s), "----x-") << "only in the area";
    EXPECT_EQ(
        reported({{"reportingMode", "ON_EVENT_DETECTION"}, {"locChgCond", "TA_RA"}}, false, 0s),
        "------");
    json crossing{{"reportingMode", "ON_EVENT_DETECTION"}, {"locChgCond", "VAL_SERVICE_AREA"}};
    EXPECT_EQ(reported(crossing, true, 0s), "--x-x-") << "the way out and the way in";
    crossing["ioInd"] = "OUTSIDE";
    EXPECT_EQ(reported(crossing, true, 0s), "--x---");
    EXPECT_EQ(reported({{"reportingMode", "PERIODIC"}, {"repPer", 20}}, false, 0s), "x-x-x-");
    EXPECT_FALSE(seal::Trigger::parse(crossing, false, 0s).has_value()) << "no area";
    EXPECT_FALSE(seal::Trigger::parse({{"reportingMode", "ONE_TIME"}}, true, 0s).has_value());
}

TEST_F(SealPlaces, ReportsGoUntilTheyAreTaken) {
    std::vector<json> heard;
    bool away = true;
    seal::PlaceReports reports(kept_reports_,
                               mailbox_,
                               book_,
                               areas_,
                               cells_,
                               [&](const std::string& owner, const std::string&, const json& one) {
                                   EXPECT_EQ(owner, "company");
                                   if (!away) {
                                       heard.push_back(one);
                                   }
                                   return !away;
                               });
    json content{{"valServerId", "dispatch"}, {"valTgtUe", kBusTarget}, {"immRep", true}};
    EXPECT_EQ(reports.create(services_, "company", content).error().where, "/notifUri");
    content["notifUri"] = "https://company/places";
    EXPECT_EQ(reports.create(services_, "stranger", content).error().status, 403);
    auto other = content;
    other["valTgtUe"] = user("eve");
    EXPECT_EQ(reports.create(services_, "company", other).error().status, 404);
    other = content;
    other["accuracy"] = "GEO_AREA";
    EXPECT_EQ(reports.create(services_, "company", other).error().where, "/accuracy");

    const auto made = reports.create(services_, "company", content);
    ASSERT_TRUE(made.has_value());
    EXPECT_FALSE(made->content.contains("report")) << "nobody knows yet where it is";
    EXPECT_EQ(reports.wanted(services_), std::set{kBus});
    moves(kBus, "000000010");
    reports.send(services_, now_);
    reports.send(services_, now_);
    moves(kBus, "000000020");
    away = false;
    reports.send(services_, now_);
    EXPECT_TRUE(heard.empty()) << "not at once again";
    reports.send(services_, now_ + 1s);
    reports.send(services_, now_ + 2s);
    ASSERT_EQ(heard.size(), 1U);
    EXPECT_EQ(heard[0].at("locInfo"), at_cell("000000020")) << "where it is now";
    EXPECT_EQ(heard[0].at("subscriptionId"), made->id);

    const auto now = reports.create(services_, "company", content);
    EXPECT_EQ(now->content.at("report").at("locInfo"), at_cell("000000020"));
    auto renamed = content;
    renamed["valServerId"] = "other";
    EXPECT_EQ(reports.replace(services_, "company", made->id, renamed).error().status, 400);
    EXPECT_EQ(reports.read("city", made->id).error().status, 403);
    EXPECT_EQ(reports.change(services_, "company", made->id, {{"repPeriod", 60}})->at("repPeriod"),
              60);
    EXPECT_TRUE(reports.end("company", made->id).has_value());
    EXPECT_EQ(reports.read("company", made->id).error().status, 404);
}

TEST_F(SealPlaces, ThePlacesOfThePast) {
    const seal::PlaceHistory::Settings settings{
        .most = 2, .longest = 1h, .most_places = 3, .kept = 48h};
    std::optional<seal::PlaceHistory> history(
        std::in_place, kept_history_, settings, book_, cells_);
    json content{{"target", kBusTarget}};
    EXPECT_EQ(history->create(services_, "stranger", content).error().status, 403);
    json choosy{{"target", kBusTarget}, {"posMethod", "CELLID"}};
    EXPECT_EQ(history->create(services_, "company", choosy).error().where, "/posMethod");
    const auto id = history->create(services_, "company", content);
    ASSERT_TRUE(id.has_value());
    EXPECT_EQ(history->wanted(services_), std::set{kBus});
    const auto start = now_;
    for (const char* cell : {"000000030", "000000010", "000000020", "000000010"}) {
        moves(kBus, cell);
        history->record(services_, now_);
        history->record(services_, now_ + 1s);
        now_ += 60s;
    }
    history.emplace(kept_history_, settings, book_, cells_); // a restart
    const auto cells = [&](const json& filter) {
        json out = json::array();
        const auto found = history->reports(services_, "company", kBusTarget, "", filter).value();
        for (const auto& one : found) {
            out.push_back(one.at("locData").at("bus-2").at(
                "/userLocation/nrLocation/ncgi/nrCellId"_json_pointer));
        }
        return out;
    };
    EXPECT_EQ(cells(nullptr), json({"000000010", "000000020", "000000010"})) << "three are kept";
    EXPECT_EQ(cells({{"locArea", area("x", 25.0, 500).at("locations")[0]}}),
              json({"000000010", "000000010"}));
    const auto time = sbi_core::format_rfc3339(start + 150s);
    EXPECT_EQ(cells({{"time", time}}), json({"000000020"})) << "where it was then";
    EXPECT_EQ(cells({{"time", time}, {"duration", 60}}), json({"000000010"}));
    EXPECT_TRUE(history->reports(services_, "city", kBusTarget, "", nullptr)->empty())
        << "it did not ask for it";
    EXPECT_EQ(history->reports(services_, "company", kBusTarget, "trams", nullptr).error().status,
              403);
    history->forget(kAnn);
    EXPECT_EQ(cells(nullptr).size(), 3U);
    history->forget(kBus);
    EXPECT_TRUE(cells(nullptr).empty()) << "the customer does not agree any more";
    EXPECT_TRUE(history->end("company", *id).has_value());
    EXPECT_TRUE(kept_history_.kept.empty());
}

TEST_F(SealPlaces, ANewPlaceIsAnEvent) {
    const json event{{"eventId", "LM_LOCATION_INFO_CHANGE"},
                     {"identities", {{{"valTgtUes", {user("ann")}}, {"velocityReq", true}}}}};
    EXPECT_EQ(events_
                  ->subscribe(services_,
                              "city",
                              wanted({{"eventId", "LM_LOCATION_INFO_CHANGE"},
                                      {"identities",
                                       {{{"valSvcId", "trams"}, {"valTgtUes", {user("ann")}}}}}}))
                  .error()
                  .status,
              404)
        << "the tram knows no phone of hers";
    const auto made = events_->subscribe(services_, "company", wanted(event));
    ASSERT_TRUE(made.has_value());
    EXPECT_FALSE(made->content.at("eventSubs")[0].at("identities")[0].contains("velocityReq"));
    EXPECT_EQ(events_->wanted(services_), std::set{kAnn});
    moves(kBus, "000000010");
    moves(kAnn, "000000010");
    moves(kAnn, "000000010");
    ASSERT_TRUE(subscriber_.has(1));
    const std::lock_guard lock(subscriber_.mutex);
    ASSERT_EQ(subscriber_.heard.size(), 1U);
    const auto& info = subscriber_.heard[0].at("lmInfos")[0];
    EXPECT_EQ(info.at("valTgtUe"), user("ann"));
    EXPECT_EQ(info.at("locInfo"), at_cell("000000010"));
}

TEST_F(SealPlaces, WhoLeavesAnAreaAndWhoComes) {
    ASSERT_TRUE(
        events_
            ->subscribe(
                services_,
                "company",
                wanted({{"eventId", "LM_LOCATION_DEVIATION_MONITOR"},
                        {"areaInt",
                         {{{"tgtUes", {user("ann")}}, {"valSvcId", "depot"}, {"notInt", 60}}}}}))
            .has_value());
    events_->watch(services_, now_); // nothing is known
    moves(kAnn, "000000010");
    events_->watch(services_, now_);
    events_->watch(services_, now_ + 30s);
    ASSERT_TRUE(subscriber_.has(1));
    events_->watch(services_, now_ + 61s); // the interval is over
    ASSERT_TRUE(subscriber_.has(2));
    moves(kAnn, "000000020");
    events_->watch(services_, now_ + 62s);
    ASSERT_TRUE(subscriber_.has(3));
    const std::lock_guard lock(subscriber_.mutex);
    EXPECT_EQ(subscriber_.heard.size(), 3U);
    EXPECT_EQ(subscriber_.heard[0].at("locAdhr")[0].at("notifType"), "NOTIFY_PRESENCE");
    EXPECT_EQ(subscriber_.heard[1], subscriber_.heard[0]);
    EXPECT_EQ(subscriber_.heard[2].at("locAdhr")[0].at("notifType"), "NOTIFY_ABSENCE");
    EXPECT_EQ(subscriber_.heard[2].at("locAdhr")[0].at("locInfo"), at_cell("000000020"));
}

TEST_F(SealPlaces, AnAreaThatGoesWithAPhone) {
    const auto subscribe = [&](const json& where) {
        return events_->subscribe(services_,
                                  "company",
                                  wanted({{"eventId", "LM_LOCATION_AREA_MONITOR"},
                                          {"locAreaMon", {{{"locInfoCri", where}}}}}));
    };
    EXPECT_EQ(subscribe({{"valSvcAreaId", "moon"}}).error().status, 404);
    ASSERT_TRUE(
        subscribe({{"refUe", {{"valTgtUe", user("ann")}, {"proxRange", 1500}}}}).has_value());
    EXPECT_EQ(events_->wanted(services_), (std::set{kAnn, kBus}));
    moves(kAnn, "000000010");
    events_->watch(services_, now_);
    moves(kBus, "000000020");
    events_->watch(services_, now_);
    ASSERT_TRUE(subscriber_.has(1));
    moves(kAnn, "000000030"); // she goes, the bus stays
    events_->watch(services_, now_);
    events_->watch(services_, now_);
    ASSERT_TRUE(subscriber_.has(2));
    const std::lock_guard lock(subscriber_.mutex);
    EXPECT_EQ(subscriber_.heard.size(), 2U);
    EXPECT_EQ(subscriber_.heard[0].at("locAreaMonRep")[0], json({{"curPreUEs", {kBusTarget}}}));
    EXPECT_EQ(subscriber_.heard[1].at("locAreaMonRep")[0],
              json({{"moveInOutUEs", {{"moveOutUEs", {kBusTarget}}, {"numUEsMovedOut", 1}}}}));
}

// A dispatch application and two phones, with the real nrf, nef and seal.
TEST(Seal, TheDispatcherKnowsWhereTheBusesAre) {
    const auto url = clean_valkey();
    if (url.empty()) {
        GTEST_SKIP() << "no Valkey";
    }
    nf_test::Peers peers;
    std::ifstream in(std::string(CONFIG_TEMPLATES) + "/nef.json");
    auto nef_config = json::parse(in);
    nef_config["udm_base_url"] = peers.base();
    nef_config["pcf_base_url"] = peers.base();
    const auto nef_file = std::string(::testing::TempDir()) + "seal-test-nef.json";
    std::ofstream(nef_file) << nef_config.dump();
    auto services = services_with_phones(nf_test::kTestAfInstanceId, "city");
    services[0]["follow_places"] = true;
    settings_of_seal(url, services, json::array(), {{"cells", nf_test::kCells}});
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
    ::setenv("NEF_CONFIG_FILE", nef_file.c_str(), 1);
    nf_test::SpawnedProcess nef(NEF_PATH);
    ::unsetenv("NEF_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7790));
    std::optional<nf_test::SpawnedProcess> seal(std::in_place, SEAL_PATH);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    EXPECT_TRUE(nf_test::wait_registered("AF", "ss-lr"));
    EXPECT_TRUE(
        nf_test::wait_until_ready([&] { return peers.followed() == 6; }, std::chrono::seconds(70)))
        << "the place, the loss and the return of two phones";

    http2::Client client(nf_test::tls_of("af"));
    const auto moves = [&](const std::string& gpsi, const std::string& cell) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = peers.callback(gpsi, "LOCATION_REPORTING");
        req.headers.emplace("content-type", "application/json");
        req.body = json::array({{{"referenceId", 0},
                                 {"eventType", "LOCATION_REPORTING"},
                                 {"timeStamp", "2027-01-02T08:00:00Z"},
                                 {"report", {{"location", nf_test::in_cell(cell)}}}}})
                       .dump();
        const auto resp = client.send(req);
        return resp ? static_cast<int>(resp->status) : 0;
    };
    Asker ask;
    const auto token = token_of(nf_test::kTestAfInstanceId);
    EXPECT_EQ(ask(token,
                  "POST",
                  "/ss-vsac/v1/areas/configure",
                  {{"valSvcAreas", {area("depot", 25.0, 500)}}})
                  .status,
              200);
    EXPECT_EQ(json::parse(ask(token, "GET", "/ss-vsac/v1/areas?val-svc-area-ids=depot").body)
                  .at("valSvcAreas")
                  .size(),
              1U);
    EXPECT_EQ(ask(token, "GET", "/ss-vsac/v1/areas?val-svc-area-ids=moon").body, "{}");
    const auto traced = ask(token, "POST", "/ss-lhie/v1/configurations", {{"target", kBusTarget}});
    ASSERT_EQ(traced.status, 201) << traced.body;
    const auto trigger = ask(token,
                             "POST",
                             "/ss-lr/v1/trigger-configurations",
                             {{"valServerId", "dispatch"},
                              {"valTgtUe", kBusTarget},
                              {"immRep", true},
                              {"notifUri", peers.base() + "/near"}});
    ASSERT_EQ(trigger.status, 201) << trigger.body;
    const auto at = trigger.headers.find("location")->second;
    EXPECT_EQ(ask(token, "GET", at).status, 200);

    EXPECT_EQ(moves(kBus, "000000020"), 204);
    EXPECT_EQ(moves(kAnn, "000000010"), 204);
    ASSERT_TRUE(nf_test::wait_until_ready([&] { return !peers.told("/near").empty(); }, 10s));
    EXPECT_EQ(peers.told("/near")[0].at("locInfo").at("userLocation"),
              nf_test::in_cell("000000020"));

    const auto near = [&](const std::string& more) {
        const auto resp = ask(token, "GET", "/ss-lair/v1/location-retrievals?" + more);
        EXPECT_EQ(resp.status, 200) << resp.body;
        return json::parse(resp.body).size();
    };
    const auto here = "location-info=" + sbi_core::uri::encode_path_segment(
                                             json{{"geographicArea", circle(25.0, 1)}}.dump());
    EXPECT_EQ(near(here + "&range=100"), 1U);
    EXPECT_EQ(near(here + "&range=1100.5"), 2U);
    EXPECT_EQ(near(here + "&val-svc-area-id=depot&range=0"), 1U);
    EXPECT_EQ(ask(token, "GET", "/ss-lair/v1/location-retrievals?" + here + "&range=x").status,
              400);

    seal.reset(); // what it knew outlives a restart
    seal.emplace(SEAL_PATH);
    ::unsetenv("SEAL_CONFIG_FILE");
    ASSERT_TRUE(nf_test::wait_tcp_listening(7861));
    EXPECT_EQ(near(here + "&range=1100.5"), 2U);
    const auto past = ask(token,
                          "GET",
                          "/ss-lhie/v1/reports?target-id=" +
                              sbi_core::uri::encode_path_segment(kBusTarget.dump()));
    ASSERT_EQ(past.status, 200) << past.body;
    EXPECT_EQ(json::parse(past.body).at("reports").size(), 1U);

    EXPECT_EQ(ask(token, "DELETE", at).status, 204);
    EXPECT_EQ(ask(token, "DELETE", traced.headers.find("location")->second).status, 204);
}

} // namespace
