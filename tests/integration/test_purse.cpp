// ADR-1002: purses, on the real charging database. The provisioning's store opens and ends them,
// the balance management's holds and debits their money.

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <pqxx/pqxx>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../../bss/balance-management/src/store.hpp"
#include "provisioning_store.hpp"

#include <gtest/gtest.h>

using nlohmann::json;
using namespace std::chrono_literals;

namespace {

std::string env_or(const char* name, const char* fallback) {
    const char* v = std::getenv(name);
    return v != nullptr && *v != '\0' ? v : fallback;
}

class Purse : public ::testing::Test {
protected:
    // The sender has 100 EUR, the seller nothing.
    void SetUp() override {
        static std::atomic<int> count{0};
        const auto run = std::to_string(::getpid()) + std::to_string(count++);
        const auto digits = std::string(10 - run.size(), '0') + run;
        purse_ = "purse-" + run;
        sender_ = "imsi-9991" + digits;
        seller_ = "imsi-9992" + digits;
        driver_ = "imsi-9993" + digits;
        drone_ = "af-drone-" + run;
        for (const auto& [who, amount] : {std::pair(sender_, 100), {seller_, 0}, {driver_, 5}}) {
            sql("INSERT INTO balance_mgmt.bucket (id, usage_type, remaining_value_unit, "
                "remaining_value_amount, reserved_value_amount, status) VALUES ('" +
                who + "', 'monetary', 'EUR', " + std::to_string(amount) + ", 0, 'active')");
        }
    }
    void sql(const std::string& statement) const {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec(statement);
        t.commit();
    }
    double has(const std::string& bucket) const {
        pqxx::connection c(charging_);
        pqxx::nontransaction n(c);
        return n
            .exec("SELECT (remaining_value_amount + reserved_value_amount)::float8 FROM "
                  "balance_mgmt.bucket WHERE id = '" +
                  bucket + "'")
            .one_field()
            .as<double>();
    }
    std::string open(json more = json::object()) {
        json body{
            {"purse", purse_}, {"owner", sender_}, {"amount", 40}, {"members", {driver_, drone_}}};
        body.update(more);
        const auto r = provisioning_.open_purse(body);
        why_ = r.error.value_or("");
        return r.status;
    }
    json state() { return provisioning_.purse(purse_).value(); }
    // As the CHF: the shared balance of the user, else the user's own.
    auto move(const std::string& who, const std::string& session, double amount, double cost = 0) {
        const auto shared = balance_.find_shared_bucket_for(who);
        bss_sid::ReserveBalance out{};
        out.bucket = bss_sid::BucketRef{};
        out.bucket->id = shared.has_value() ? shared->id.value() : who;
        out.amount = bss_sid::Quantity{};
        out.amount->amount = amount;
        out.amount->units = "EUR";
        out.relatedParty.push_back({.id = who, .href = {}, .name = {}, .role = "user"});
        return balance_.reserve(
            out, session, std::nullopt, cost > 0 ? std::optional(cost) : std::nullopt);
    }
    bool hold(const std::string& who, const std::string& session, double amount) {
        return move(who, purse_ + session, amount).succeeded;
    }
    void settle(const std::string& who, const std::string& session, double held, double cost) {
        const auto done = move(who, purse_ + session, -held, cost);
        EXPECT_TRUE(done.succeeded) << "nothing was held there";
        if (cost > 0) {
            EXPECT_EQ(done.debited, "completed");
        }
    }

    std::string charging_ =
        env_or("TEST_BALANCE_POSTGRES_URL", "postgresql://postgres@127.0.0.1:5434/charging");
    std::string purse_, sender_, seller_, driver_, drone_, why_;
    provisioning::UdrAdapter udr_{{}, {}};
    provisioning::ProductCatalog catalog_{
        [](const auto&) -> tl::expected<sbi_core::http2::ClientResponse, std::string> {
            return tl::unexpected(std::string("not needed here"));
        },
        "",
        std::chrono::seconds(0)};
    provisioning::ProvisioningStore provisioning_{
        env_or("PROVISIONING_ORCHESTRATION_DATABASE_URL",
               "postgresql://postgres@127.0.0.1:5434/orchestration"),
        charging_,
        4,
        udr_,
        catalog_};
    balance_management::BalanceStore balance_{"https://127.0.0.1", charging_, 8};
};

} // namespace

TEST_F(Purse, ItPaysForItsMembersAndGivesTheRestBack) {
    ASSERT_EQ(open(), "completed") << why_;
    EXPECT_EQ(has(sender_), 60.0);
    // Each company has its limit, by the name under which it is charged.
    ASSERT_EQ(provisioning_
                  .set_company_limit(
                      {{"company", purse_}, {"party", drone_}, {"amount", 10}, {"period", "none"}})
                  .status,
              "completed");
    EXPECT_TRUE(hold(drone_, "-flight", 10));
    settle(drone_, "-flight", 10, 7.5);
    EXPECT_FALSE(hold(drone_, "-again", 3)) << "7.5 and 3 of 10";
    EXPECT_TRUE(hold(driver_, "-call", 4));
    settle(driver_, "-call", 4, 1.25);
    EXPECT_EQ(state().at("remaining"), 31.25);

    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(state().at("state"), "closed");
    EXPECT_EQ(state().at("rest"), 31.25);
    EXPECT_EQ(has(sender_), 91.25);
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed") << "a second time";
    EXPECT_EQ(has(sender_), 91.25) << "the rest came back twice";

    EXPECT_TRUE(hold(driver_, "-home", 5)) << "the driver's own balance again";
    settle(driver_, "-home", 5, 5);
    EXPECT_EQ(has(driver_), 0.0);
}

TEST_F(Purse, ItWaitsForTheSessionsThatRunAndTakesNoNewOnes) {
    ASSERT_EQ(open(), "completed") << why_;
    ASSERT_TRUE(hold(driver_, "-call", 4));
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(state().at("state"), "closing");
    EXPECT_EQ(has(sender_), 60.0);
    EXPECT_FALSE(hold(driver_, "-call", 1)) << "the call gets no more";
    // A new session is the member's own, although the purse still waits for the call.
    EXPECT_FALSE(hold(drone_, "-flight", 1)) << "it has no balance of its own";
    EXPECT_TRUE(hold(driver_, "-second", 1)) << "the driver has 5";
    settle(driver_, "-second", 1, 1);
    EXPECT_EQ(has(driver_), 4.0);
    EXPECT_EQ(has(purse_), 40.0);
    EXPECT_EQ(provisioning_.end_purses(), 0U);
    settle(driver_, "-call", 4, 3);
    EXPECT_EQ(provisioning_.end_purses(), 1U);
    EXPECT_EQ(has(sender_), 97.0);
    EXPECT_EQ(has(driver_), 4.0);
}

TEST_F(Purse, ItEndsByItself) {
    ASSERT_EQ(open({{"until", "2020-01-01T00:00:00Z"}}), "rejected");
    ASSERT_EQ(open({{"until", "2999-01-01T00:00:00+04:00"}}), "completed") << why_;
    EXPECT_EQ(state().at("until"), "2998-12-31T20:00:00Z");
    EXPECT_EQ(provisioning_.end_purses(), 0U);
    sql("UPDATE balance_mgmt.purse SET ends_at = now() WHERE bucket_id = '" + purse_ + "'");
    EXPECT_TRUE(hold(driver_, "-late", 1)) << "nobody has closed it, and the driver has money";
    settle(driver_, "-late", 1, 1);
    EXPECT_EQ(has(driver_), 4.0);
    EXPECT_EQ(has(purse_), 40.0);
    EXPECT_EQ(provisioning_.end_purses(), 1U);
    EXPECT_EQ(has(sender_), 100.0);
}

// The purse opens and closes while its members have sessions: each session is settled where its
// money is held.
TEST_F(Purse, ASessionStaysWithTheBalanceItBeganOn) {
    ASSERT_TRUE(hold(driver_, "-before", 2));
    ASSERT_EQ(open(), "completed") << why_;
    EXPECT_TRUE(hold(driver_, "-before", 1)) << "still from the driver";
    ASSERT_TRUE(hold(driver_, "-in", 2));
    settle(driver_, "-before", 3, 2);
    EXPECT_EQ(has(driver_), 3.0);
    EXPECT_EQ(has(purse_), 40.0);
    settle(driver_, "-in", 2, 1);
    EXPECT_EQ(has(purse_), 39.0);
    EXPECT_EQ(has(driver_), 3.0);
}

TEST_F(Purse, TheMoneyMovesWhenBothHaveConfirmed) {
    const json keys{{"payTo", seller_}, {"confirmBy", {"buyer", "seller"}}};
    ASSERT_EQ(open(keys), "completed") << why_;
    EXPECT_EQ(provisioning_.confirm_purse(purse_, {{"party", "somebody"}}).status, "rejected");
    EXPECT_EQ(provisioning_.confirm_purse(purse_, {{"party", "buyer"}}).status, "completed");
    EXPECT_EQ(provisioning_.confirm_purse(purse_, {{"party", "buyer"}}).status, "completed");
    EXPECT_EQ(state().at("state"), "open") << "one key, twice";
    EXPECT_EQ(has(seller_), 0.0);
    EXPECT_EQ(provisioning_.confirm_purse(purse_, {{"party", "seller"}}).status, "completed");
    EXPECT_EQ(state().at("got"), json::array({seller_}));
    EXPECT_EQ(has(seller_), 40.0);
    EXPECT_EQ(has(sender_), 60.0);

    purse_ += "-2";
    ASSERT_EQ(open(keys), "completed") << why_;
    EXPECT_EQ(provisioning_.confirm_purse(purse_, {{"party", "seller"}}).status, "completed");
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(provisioning_.confirm_purse(purse_, {{"party", "buyer"}}).status, "conflict");
    EXPECT_EQ(has(sender_), 60.0) << "without the second key the buyer has it back";
    EXPECT_EQ(has(seller_), 40.0);
}

// Closed in the middle of a rush by two at once: what was served is paid, nothing is lost or made.
TEST_F(Purse, ClosedInARushTheMoneyAddsUp) {
    ASSERT_EQ(open(), "completed") << why_;
    std::atomic<int> served{0};
    std::vector<std::future<void>> all;
    for (int i = 0; i < 40; ++i) {
        all.push_back(std::async(std::launch::async, [&, i] {
            const auto session = "-" + std::to_string(i);
            if (i % 20 == 10) {
                provisioning_.close_purse(purse_);
            } else if (hold(drone_, session, 0.5)) {
                std::this_thread::sleep_for(5ms);
                settle(drone_, session, 0.5, 0.25);
                ++served;
            }
        }));
    }
    for (auto& one : all) {
        one.get();
    }
    provisioning_.end_purses();
    EXPECT_EQ(state().at("state"), "closed");
    EXPECT_DOUBLE_EQ(has(sender_), 100.0 - 0.25 * served);
    EXPECT_EQ(has(purse_), 0.0);
}

TEST_F(Purse, SeveralOwnersPayAndGetBackEqualParts) {
    sql("UPDATE balance_mgmt.bucket SET remaining_value_amount = 100 WHERE id IN ('" + seller_ +
        "', '" + driver_ + "')");
    const json three{{"purse", purse_},
                     {"owners", {sender_, seller_, driver_}},
                     {"amount", 10},
                     {"members", {drone_}}};
    ASSERT_EQ(provisioning_.open_purse(three).status, "completed");
    EXPECT_NEAR(has(sender_) + has(seller_) + has(driver_), 290.0, 1e-9);
    EXPECT_NEAR(has(driver_), 100 - 10.0 / 3, 1.1e-6);
    EXPECT_TRUE(hold(drone_, "-ride", 6));
    settle(drone_, "-ride", 6, 6);
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_NEAR(has(sender_) + has(seller_) + has(driver_), 294.0, 1e-9);
    EXPECT_NEAR(has(sender_), 98.0, 2.1e-6);
}

TEST_F(Purse, TheRestCanGoToTheMembersOrToAnother) {
    ASSERT_EQ(open({{"restTo", "members"}, {"members", {driver_, seller_, drone_}}}), "completed");
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(has(driver_), 25.0) << "the drone's company has no balance, the two others share";
    EXPECT_EQ(has(seller_), 20.0);

    purse_ += "-2";
    ASSERT_EQ(open({{"restTo", seller_}}), "completed") << why_;
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(has(seller_), 60.0);
    EXPECT_EQ(has(sender_), 20.0);
}

TEST_F(Purse, WhatWasLentComesBack) {
    ASSERT_EQ(open({{"repaidBy", driver_}, {"members", {driver_}}}), "completed") << why_;
    EXPECT_TRUE(hold(driver_, "-a", 3));
    settle(driver_, "-a", 3, 3);
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(has(sender_), 100.0);
    EXPECT_EQ(has(driver_), 2.0);

    purse_ += "-2";
    ASSERT_EQ(open({{"repaidBy", driver_}, {"members", {driver_}}}), "completed") << why_;
    EXPECT_TRUE(hold(driver_, "-b", 9));
    settle(driver_, "-b", 9, 9);
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(state().at("repaid"), 2.0) << "no more than the borrower has";
    EXPECT_EQ(has(driver_), 0.0);
    EXPECT_EQ(has(sender_), 93.0);
}

TEST_F(Purse, MembersComeAndGo) {
    ASSERT_EQ(open({{"members", {drone_}}}), "completed") << why_;
    const auto change = [this](const json& what) {
        return provisioning_.change_purse_members(purse_, what).status;
    };
    EXPECT_FALSE(balance_.find_shared_bucket_for(driver_).has_value());
    EXPECT_EQ(change({{"add", {driver_, drone_}}}), "completed");
    EXPECT_EQ(state().at("members").size(), 2U);
    ASSERT_TRUE(hold(driver_, "-x", 5));
    EXPECT_EQ(change({{"remove", {driver_}}}), "completed");
    settle(driver_, "-x", 5, 1);
    EXPECT_EQ(has(purse_), 39.0) << "the use that ran is still paid by the purse";
    EXPECT_FALSE(balance_.find_shared_bucket_for(driver_).has_value());
    EXPECT_EQ(change({{"add", json::array()}}), "rejected");
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(change({{"add", {driver_}}}), "notFound");
}

TEST_F(Purse, NoMoneyIsMadeByRounding) {
    ASSERT_EQ(open({{"amount", 40.0000019}}), "completed") << why_;
    EXPECT_NEAR(has(sender_) + has(purse_), 100.0, 1e-9);
    EXPECT_EQ(provisioning_.close_purse(purse_).status, "completed");
    EXPECT_EQ(has(sender_), 100.0);
}

TEST_F(Purse, WhatCannotBeOpened) {
    EXPECT_EQ(open({{"amount", 100.5}}), "conflict") << "more than the owner has";
    EXPECT_EQ(has(sender_), 100.0);
    EXPECT_FALSE(provisioning_.purse(purse_).has_value());
    EXPECT_EQ(open({{"amount", 0}}), "rejected");
    EXPECT_EQ(open({{"owner", "nobody-" + purse_}}), "notFound");
    EXPECT_EQ(open({{"members", json::array()}}), "rejected");
    EXPECT_EQ(open({{"payTo", seller_}}), "rejected") << "no confirmBy";
    EXPECT_EQ(open({{"until", "tomorrow"}}), "rejected");
    EXPECT_EQ(open({{"until", "2999-13-45T00:00:00Z"}}), "rejected");
    EXPECT_EQ(open({{"other", 1}}), "rejected");
    ASSERT_EQ(open(), "completed") << why_;
    EXPECT_EQ(open(), "conflict") << "the name is taken";
    EXPECT_EQ(has(sender_), 60.0);
    const auto first = purse_;
    purse_ += "-in";
    EXPECT_EQ(open({{"owner", first}}), "notFound") << "a purse in a purse";
}
