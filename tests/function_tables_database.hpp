// ADR-1112: an empty database with the business tables of the functions, as the migrations make it,
// for one test after the other. FUNCTION_TABLES_TEST_DATABASE_URL names it.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <pqxx/pqxx>
#include <set>
#include <string>

#include "../bss/node-config/src/function_tables.hpp"

#include <gtest/gtest.h>

namespace nf_test {

struct FunctionTablesDatabase : ::testing::Test {
    std::string url;
    std::optional<pqxx::connection> turn;
    std::optional<node_config::FunctionTables> tables;

    void SetUp() override {
        const auto* env = std::getenv("FUNCTION_TABLES_TEST_DATABASE_URL");
        if (env == nullptr) {
            GTEST_SKIP() << "FUNCTION_TABLES_TEST_DATABASE_URL is not set";
        }
        url = env;
        turn.emplace(url); // one test after the other has the database
        pqxx::nontransaction(*turn).exec("SELECT pg_advisory_lock(1112)");
        std::set<std::filesystem::path> files;
        for (const auto& file : std::filesystem::directory_iterator(
                 std::string(SOURCE_ROOT) + "/deploy/db/migrations/functions")) {
            files.insert(file.path());
        }
        pqxx::connection db(url);
        pqxx::work txn(db);
        txn.exec("SET client_min_messages = warning");
        for (const auto& schema : schemas()) {
            txn.exec("DROP SCHEMA IF EXISTS " + schema + " CASCADE");
            if (schema != "common") { // the login of the function, as in databases.sql
                txn.exec("DO $$ BEGIN IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = '" +
                         schema + "') THEN CREATE ROLE " + schema + " LOGIN; END IF; END $$");
            }
        }
        for (const auto& file : files) {
            std::ifstream in(file);
            txn.exec(std::string(std::istreambuf_iterator<char>(in), {}));
        }
        txn.commit();
        tables.emplace(url);
    }
    static std::set<std::string> schemas() {
        std::set<std::string> out{"common"};
        for (const auto& table : node_config::FunctionTables::declared().at("tables")) {
            auto name = table.at("function").get<std::string>();
            std::ranges::replace(name, '-', '_');
            out.insert(name);
        }
        return out;
    }

    // The database as the function `name` reads it.
    std::string as(const std::string& name) const {
        auto out = url;
        const auto user = out.find("://") + 3;
        const auto at = out.find('@');
        out.replace(user, at == std::string::npos ? 0 : at - user, name);
        if (at == std::string::npos) {
            out.insert(user + name.size(), "@");
        }
        return out;
    }
};

} // namespace nf_test
