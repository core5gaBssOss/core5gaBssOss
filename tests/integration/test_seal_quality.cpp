// ADR-1091, step D of SEAL: a quality for users and for groups.

#include <nlohmann/json.hpp>

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>

#include "groups.hpp"
#include "quality.hpp"
#include "seal_testing.hpp"
#include "spawn_guard.hpp"
#include "val_services.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace seal_testing;
using namespace std::chrono_literals;

const std::string kAnn = "msisdn-9997000001";
const std::string kBus = "msisdn-9997000002";

// The core: which phone has which quality.
struct Core : seal::QualityOrders {
    tl::expected<std::string, seal::Refusal> order(const std::string& gpsi,
                                                   const seal::Quality& quality) override {
        const std::lock_guard lock(mutex);
        if (refuses.contains(gpsi)) {
            return tl::make_unexpected(seal::Refusal{.status = 403, .why = "no", .where = ""});
        }
        const auto uri = "https://nef/" + std::to_string(++last);
        there[uri] = gpsi + " " + quality.reference;
        return uri;
    }
    bool cancel(const std::string& uri) override {
        const std::lock_guard lock(mutex);
        return !away && there.erase(uri) > 0;
    }
    std::multiset<std::string> now() {
        const std::lock_guard lock(mutex);
        std::multiset<std::string> out;
        for (const auto& [uri, what] : there) {
            out.insert(what);
        }
        return out;
    }
    bool becomes(const std::multiset<std::string>& wanted) {
        return nf_test::wait_until_ready([&] { return now() == wanted; }, 5s);
    }
    std::mutex mutex;
    int last = 0;
    bool away = false;
    std::set<std::string> refuses;
    std::map<std::string, std::string> there;
};

class SealQuality : public ::testing::Test {
protected:
    SealQuality() {
        auto setting = services_setting("company", "city");
        setting[0]["users"][0]["gpsi"] = kAnn;
        setting[0]["users"][1]["gpsi"] = kBus;
        services_ = std::make_shared<const seal::ValServices>(*seal::parse_val_services(setting));
        start();
        groups_.tell([this](const auto&, const auto&, const auto&) { quality_->look_soon(); });
    }
    void start() {
        quality_.emplace(
            kept_,
            seal::NetworkQuality::Settings{.most = 3, .longest = 1h, .again = 50ms},
            [this] { return services_; },
            groups_,
            *seal::parse_qualities({{{"name", "video"}, {"qos_reference", "v"}},
                                    {{"name", "voice"}, {"qos_reference", "a"}}}),
            core_);
    }
    static json wanted(const std::string& quality, json who) {
        who["uniQosReq"] = quality;
        who["notifUri"] = "https://company/news";
        return who;
    }
    int status(const json& content, const std::string& caller = "company") {
        const auto made = quality_->create(caller, content);
        return made.has_value() ? 201 : made.error().status;
    }

    std::shared_ptr<const seal::ValServices> services_;
    Memory memory_, kept_;
    Core core_;
    seal::Groups groups_{memory_, 10, nullptr, "lan.example"};
    std::optional<seal::NetworkQuality> quality_;
};

TEST_F(SealQuality, ForOneUserAndForSeveral) {
    const json ann{{"valTgtUe", user("ann")}};
    EXPECT_EQ(status(wanted("video", ann), "stranger"), 403);
    EXPECT_EQ(status(wanted("gold", ann)), 400) << "no such quality";
    EXPECT_EQ(status(wanted("video", json::object())), 400) << "for nobody";
    EXPECT_EQ(status(wanted("video", {{"valTgtUe", user("ann")}, {"valGroupId", "g1"}})), 400);
    EXPECT_EQ(status(wanted("video", {{"valUes", {"bus-2", "bus-9"}}})), 404);
    EXPECT_TRUE(core_.now().empty());
    const auto made = quality_->create("company", wanted("video", ann));
    ASSERT_TRUE(made.has_value());
    EXPECT_TRUE(made->content.contains("duration")) << "it hears when it ends";
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " v"}));

    EXPECT_EQ(quality_->read("city", made->id).error().status, 403);
    ASSERT_TRUE(
        quality_->change("company", made->id, {{"valUes", {"bus-1", "bus-2"}}}).has_value());
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " v", kBus + " v"})) << "ann has the bus 1";
    ASSERT_TRUE(quality_->change("company", made->id, {{"uniQosReq", "voice"}}).has_value());
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " a", kBus + " a"}));
    ASSERT_TRUE(quality_->end("company", made->id).has_value());
    EXPECT_EQ(quality_->read("company", made->id).error().status, 404);
    EXPECT_TRUE(core_.becomes({}));
}

TEST_F(SealQuality, AllOrNone) {
    core_.refuses = {kBus};
    EXPECT_EQ(status(wanted("video", {{"valUes", {"bus-1", "bus-2"}}})), 403);
    EXPECT_TRUE(core_.now().empty());
    const auto made = quality_->create("company", wanted("video", {{"valUes", {"bus-1"}}}));
    ASSERT_TRUE(made.has_value());
    EXPECT_FALSE(
        quality_->change("company", made->id, {{"valUes", {"bus-1", "bus-2"}}}).has_value());
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " v"})) << "the old one stays";
    EXPECT_EQ(quality_->read("company", made->id)->at("valUes"), json({"bus-1"}));
}

TEST_F(SealQuality, WhoJoinsAGroupGetsItsQuality) {
    EXPECT_EQ(status(wanted("video", {{"valGroupId", "g1"}})), 404);
    const auto made =
        groups_.create(*services_, "company", group("g1", {{"members", {user("ann")}}}));
    ASSERT_TRUE(made.has_value());
    const auto& id = made->id;
    ASSERT_EQ(status(wanted("video", {{"valGroupId", "g1"}})), 201);
    EXPECT_EQ(core_.now(), (std::multiset{kAnn + " v"}));
    const auto members = [&](const json& list) {
        ASSERT_TRUE(groups_.change(*services_, "company", id, {{"members", list}}).has_value());
    };
    members({user("ann"), {{"valUeId", "bus-2"}}});
    EXPECT_TRUE(core_.becomes({kAnn + " v", kBus + " v"}));
    members({{{"valUeId", "bus-2"}}});
    EXPECT_TRUE(core_.becomes({kBus + " v"}));
    ASSERT_TRUE(groups_.remove(*services_, "company", id).has_value());
    EXPECT_TRUE(core_.becomes({})) << "no group, no quality";
}

TEST_F(SealQuality, WhatTheCoreDidNotTakeIsDoneLater) {
    const auto made = quality_->create("company", wanted("video", {{"valUes", {"bus-1"}}}));
    ASSERT_TRUE(made.has_value());
    {
        const std::lock_guard lock(core_.mutex);
        core_.away = true;
    }
    ASSERT_TRUE(quality_->end("company", made->id).has_value());
    quality_.reset();
    EXPECT_EQ(core_.now().size(), 1U);
    start(); // the server restarts
    {
        const std::lock_guard lock(core_.mutex);
        core_.away = false;
    }
    EXPECT_TRUE(core_.becomes({}));
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return kept_.kept.empty(); }, 5s));
}

} // namespace
