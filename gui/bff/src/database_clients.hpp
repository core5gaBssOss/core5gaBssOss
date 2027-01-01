#pragma once

// ADR-1068, ADR-1069: how the console comes to a database server. Only for this folder's sources.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <mysql.h>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <string_view>

#include "database_view.hpp"

namespace oam_gui_bff {

using nlohmann::json;

class Postgres {
public:
    Postgres(const nf_config::Database& database, const std::string& own_url) {
        const auto own = nf_config::database_of_url("iam_database_url", own_url);
        if (!own || own->host != database.host || own->port != database.port) {
            throw DatabaseUnavailable(
                "This database is on a server of its own, where the console has no login.");
        }
        const auto address = nf_config::with_database(
            json{{"iam_database_url", own_url}}, "iam_database_url", {{"name", database.name}});
        try {
            connection_.emplace(address.at("iam_database_url").get<std::string>());
            pqxx::nontransaction t(*connection_);
            t.exec("SET default_transaction_read_only = on");
            t.exec("SET statement_timeout = '5s'");
            t.exec("SET lock_timeout = '1s'");
        } catch (const pqxx::failure& e) {
            throw DatabaseUnavailable("The console cannot sign in to this database: " +
                                      std::string(e.what()));
        }
    }

    template <typename... Args> json ask(const char* statement, const Args&... args) {
        try {
            pqxx::read_transaction t(*connection_);
            const auto rows = t.exec(statement, pqxx::params{args...});
            return rows.empty() || rows[0][0].is_null() ? json(nullptr)
                                                        : json::parse(rows[0][0].as<std::string>());
        } catch (const pqxx::failure& e) {
            throw DatabaseUnavailable("The database refused the question: " +
                                      std::string(e.what()));
        }
    }

private:
    std::optional<pqxx::connection> connection_;
};

class Doris {
public:
    Doris(const nf_config::Database& database, const json& settings)
        : handle_(mysql_init(nullptr), mysql_close) {
        if (!handle_)
            throw DatabaseUnavailable("out of memory");
        // As the CHF comes to it: this server has no TLS on this port.
        my_bool no = 0;
        mysql_options(handle_.get(), MYSQL_OPT_SSL_ENFORCE, &no);
        mysql_options(handle_.get(), MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &no);
        const unsigned int seconds = 5;
        mysql_options(handle_.get(), MYSQL_OPT_CONNECT_TIMEOUT, &seconds);
        mysql_options(handle_.get(), MYSQL_OPT_READ_TIMEOUT, &seconds);
        const auto prefix = database.setting.substr(0, database.setting.size() - 4); // "host"
        const auto password = settings.value(prefix + "password", "");
        if (mysql_real_connect(handle_.get(),
                               database.host.c_str(),
                               database.user.c_str(),
                               password.c_str(),
                               "information_schema",
                               static_cast<unsigned int>(database.port),
                               nullptr,
                               0) == nullptr) {
            throw DatabaseUnavailable("The console cannot sign in to this database: " +
                                      std::string(mysql_error(handle_.get())));
        }
    }

    std::string quoted(const std::string& text) {
        std::string out(text.size() * 2 + 1, '\0');
        out.resize(mysql_real_escape_string(handle_.get(), out.data(), text.data(), text.size()));
        return "'" + out + "'";
    }

    // One object for each row, by the names of the columns; `numbers` are the ones that are
    // numbers.
    json ask(const std::string& statement, std::string_view numbers = {}) {
        if (mysql_real_query(handle_.get(), statement.data(), statement.size()) != 0)
            throw DatabaseUnavailable("The database refused the question: " +
                                      std::string(mysql_error(handle_.get())));
        const std::unique_ptr<MYSQL_RES, decltype(&mysql_free_result)> result(
            mysql_store_result(handle_.get()), mysql_free_result);
        json out = json::array();
        if (!result)
            return out;
        const auto count = mysql_num_fields(result.get());
        const auto* const fields = mysql_fetch_fields(result.get());
        while (auto* const row = mysql_fetch_row(result.get())) {
            const auto* const sizes = mysql_fetch_lengths(result.get());
            json one;
            for (unsigned int i = 0; i < count; ++i) {
                const std::string name = fields[i].name;
                if (row[i] == nullptr) {
                    one[name] = nullptr;
                } else if (const std::string text(row[i], sizes[i]);
                           numbers.find(" " + name + " ") != std::string_view::npos) {
                    one[name] = json::parse(text, nullptr, false);
                } else {
                    one[name] = text;
                }
            }
            out.push_back(std::move(one));
        }
        return out;
    }

private:
    std::unique_ptr<MYSQL, decltype(&mysql_close)> handle_;
};

} // namespace oam_gui_bff
