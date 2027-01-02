// ADR-0987: a company's shared balance with a limit for each department and each employee. The
// limits are set through the provisioning's store and enforced by the balance management's, both on
// the real charging database.

#include <atomic>
#include <cstdlib>
#include <future>
#include <pqxx/pqxx>
#include <unistd.h>
#include <vector>

#include "../../bss/balance-management/src/store.hpp"
#include "provisioning_store.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {

std::string env_or(const char* name, const char* fallback) {
    const char* v = std::getenv(name);
    return v != nullptr && *v != '\0' ? v : fallback;
}

class CompanyLimits : public ::testing::Test {
protected:
    // 100 EUR for the company, 30 a month for sales, 10 of them for the first employee.
    void SetUp() override {
        static std::atomic<int> count{0};
        const auto run = std::to_string(::getpid()) + std::to_string(count++);
        company_ = "company-" + run;
        first_ = "imsi-9997" + std::string(10 - run.size(), '0') + run;
        second_ = "imsi-9998" + std::string(10 - run.size(), '0') + run;
        execute("INSERT INTO balance_mgmt.bucket (id, usage_type, remaining_value_unit, "
                "remaining_value_amount, reserved_value_amount, status, is_shared) VALUES ('" +
                company_ + "', 'monetary', 'EUR', 100, 0, 'active', true)");
        EXPECT_EQ(limit("sales", "", 30), "completed");
        EXPECT_EQ(limit(first_, "sales", 10), "completed");
        EXPECT_EQ(limit(second_, "sales", std::nullopt), "completed");
    }

    void execute(const std::string& sql) const {
        pqxx::connection c(charging_);
        pqxx::work t(c);
        t.exec(sql);
        t.commit();
    }
    std::string limit(const std::string& party,
                      const std::string& department,
                      std::optional<double> amount,
                      const std::string& period = "month") {
        json body{{"company", company_}, {"party", party}, {"period", period}};
        if (!department.empty()) {
            body["department"] = department;
        }
        if (amount.has_value()) {
            body["amount"] = *amount;
        }
        return provisioning_.set_company_limit(body).status;
    }
    template <typename Request> Request request(const std::string& who, double amount) const {
        Request out{};
        out.bucket = bss_sid::BucketRef{};
        out.bucket->id = company_;
        out.amount = bss_sid::Quantity{};
        out.amount->amount = amount;
        out.amount->units = "EUR";
        out.relatedParty.push_back({.id = who, .href = {}, .name = {}, .role = "user"});
        return out;
    }
    auto reserve(const std::string& who, double amount) {
        return balance_.reserve(request<bss_sid::ReserveBalance>(who, amount));
    }
    // What the CHF does at the end of a session.
    void settle(const std::string& who, double held, double cost) {
        EXPECT_TRUE(reserve(who, -held).succeeded);
        EXPECT_TRUE(balance_.adjust(request<bss_sid::AdjustBalance>(who, -cost)).succeeded);
    }
    json state() { return provisioning_.company_limits(company_).value(); }
    double used(const std::string& party) {
        for (const auto& one : state().at("limits")) {
            if (one.at("party") == party) {
                return one.at("used").get<double>();
            }
        }
        return -1.0;
    }

    std::string charging_ =
        env_or("TEST_BALANCE_POSTGRES_URL", "postgresql://postgres@127.0.0.1:5434/charging");
    std::string company_, first_, second_;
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
        2,
        udr_,
        catalog_};
    balance_management::BalanceStore balance_{"https://127.0.0.1", charging_, 8};
};

} // namespace

TEST_F(CompanyLimits, EachLevelIsKeptAndARefusalHoldsNothing) {
    ASSERT_TRUE(balance_.find_shared_bucket_for(first_).has_value()) << "not a member";
    EXPECT_TRUE(reserve(first_, 8).succeeded);
    const auto employee = reserve(first_, 3);
    EXPECT_FALSE(employee.succeeded) << "8 and 3 of 10";
    EXPECT_EQ(employee.record.status, "failed");
    EXPECT_EQ(employee.record.reason, "the limit of " + first_ + " is reached");
    EXPECT_EQ(state().at("remaining"), 92.0);
    EXPECT_EQ(state().at("reserved"), 8.0);
    EXPECT_EQ(used("sales"), 8.0) << "the refusal was counted for the department";

    EXPECT_TRUE(reserve(second_, 22).succeeded) << "just the rest of the department";
    const auto department = reserve(second_, 0.5);
    EXPECT_FALSE(department.succeeded);
    EXPECT_EQ(department.record.reason, "the limit of sales is reached");

    settle(first_, 8, 2.5); // only what was used counts
    EXPECT_EQ(used(first_), 2.5);
    EXPECT_EQ(used("sales"), 24.5);
    EXPECT_TRUE(reserve(first_, 5.5).succeeded);
    EXPECT_FALSE(reserve(second_, 0.5).succeeded);

    // The company's own level is its balance.
    EXPECT_EQ(limit("sales", "", 1000), "completed");
    EXPECT_EQ(used("sales"), 30.0) << "a new amount forgets nothing";
    EXPECT_FALSE(reserve(second_, 70.1).succeeded) << "70 are left";
    EXPECT_TRUE(reserve(second_, 70).succeeded);
    EXPECT_EQ(state().at("remaining"), 0.0);
}

TEST_F(CompanyLimits, ManyAtOnceNeverPassALimit) {
    std::vector<std::future<bool>> all;
    for (int i = 0; i < 60; ++i) {
        all.push_back(std::async(std::launch::async, [&, i] {
            return reserve(i % 2 == 0 ? first_ : second_, 1).succeeded;
        }));
    }
    int done = 0;
    for (auto& one : all) {
        done += one.get() ? 1 : 0;
    }
    EXPECT_LE(used(first_), 10.0);
    EXPECT_LE(used("sales"), 30.0);
    EXPECT_EQ(used("sales"), done);
    EXPECT_EQ(state().at("reserved"), done);
    EXPECT_EQ(done, 30) << "10 for the first, 20 of the 30 for the second";
}

TEST_F(CompanyLimits, ANewPeriodStartsAtZero) {
    ASSERT_EQ(limit(second_, "sales", 5, "day"), "completed");
    ASSERT_TRUE(reserve(second_, 5).succeeded);
    ASSERT_FALSE(reserve(second_, 1).succeeded);
    execute("UPDATE balance_mgmt.spending_limit SET period_start = period_start - interval '1 day' "
            "WHERE bucket_id = '" +
            company_ + "' AND party_id = '" + second_ + "'");
    EXPECT_EQ(used(second_), 0.0);
    EXPECT_TRUE(reserve(second_, 1).succeeded);
    EXPECT_EQ(used(second_), 1.0);
    EXPECT_TRUE(reserve(second_, -5).succeeded) << "held yesterday";
    EXPECT_EQ(used(second_), 0.0) << "never below zero";
}

TEST_F(CompanyLimits, WhatIsNotALimitIsRejected) {
    EXPECT_EQ(limit("imsi-999700000000001", "no-such-department", 1), "rejected");
    EXPECT_EQ(limit("marketing", "sales", 1), "rejected") << "a department in a department";
    EXPECT_EQ(limit(first_, second_, 1), "rejected");
    EXPECT_EQ(limit(first_, "sales", -1), "rejected");
    EXPECT_EQ(limit(first_, "sales", 1, "year"), "rejected");
    EXPECT_EQ(limit("", "", 1), "rejected");
    EXPECT_EQ(provisioning_.set_company_limit({{"company", "nobody"}, {"party", "sales"}}).status,
              "notFound");
    EXPECT_EQ(
        provisioning_.set_company_limit({{"company", company_}, {"party", "sales"}, {"limit", 5}})
            .status,
        "rejected")
        << "a misspelt member would lift the limit";
    EXPECT_FALSE(provisioning_.company_limits("nobody").has_value());
    EXPECT_EQ(state().at("limits").size(), 3U);
}
