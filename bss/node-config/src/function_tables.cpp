#include "function_tables.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <pqxx/pqxx>
#include <regex>
#include <utility>
#include <vector>

#include "etcd.hpp"
#include "function_tables_json.hpp"
#include "nodes.hpp"

namespace node_config {

using nlohmann::json;

namespace {

struct Column {
    std::string name, title, type;
    bool key = false;
    bool required = false;
    std::optional<std::regex> pattern;
    json values, minimum, maximum;
};

struct Table {
    json declaration;
    std::string function, name, at; // at: schema and table
    bool of_operator = false;
    bool newest_first = false;
    bool personal = false; // who reads it needs a right of their own (ADR-1114)
    std::vector<Column> columns;
};

// Names of tables and columns come from here alone, never from a request.
const std::vector<Table>& all_tables() {
    static const auto kAll = [] {
        std::vector<Table> out;
        for (const auto& file : json::parse(kFunctionTablesJson)) {
            for (const auto& one : file.at("tables")) {
                Table table;
                table.function = file.at("function").get<std::string>();
                table.declaration = one;
                table.declaration["function"] = table.function;
                table.name = one.at("name").get<std::string>();
                auto schema = table.function;
                std::ranges::replace(schema, '-', '_');
                table.at = schema + "." + table.name;
                table.of_operator = one.at("writer") == "operator";
                table.newest_first = one.value("newest_first", false);
                table.personal = one.value("personal", false);
                for (const auto& c : one.at("columns")) {
                    Column column{.name = c.at("name").get<std::string>(),
                                  .title = c.at("title").get<std::string>(),
                                  .type = c.at("type").get<std::string>(),
                                  .key = c.value("key", false),
                                  .required = c.value("required", false),
                                  .pattern = std::nullopt,
                                  .values = c.value("values", json()),
                                  .minimum = c.value("minimum", json()),
                                  .maximum = c.value("maximum", json())};
                    if (c.contains("pattern")) {
                        column.pattern.emplace(c.at("pattern").get<std::string>());
                    }
                    table.columns.push_back(std::move(column));
                }
                out.push_back(std::move(table));
            }
        }
        return out;
    }();
    return kAll;
}

const Table& table_of(const std::string& function, const std::string& name) {
    const auto it = std::ranges::find_if(
        all_tables(), [&](const Table& t) { return t.function == function && t.name == name; });
    if (it == all_tables().end()) {
        throw Refused(404, function + " has no table " + name);
    }
    return *it;
}

const char* sql_type(const Column& c) {
    static const std::map<std::string, const char*> kTypes{{"text", "text"},
                                                           {"choice", "text"},
                                                           {"integer", "bigint"},
                                                           {"number", "double precision"},
                                                           {"boolean", "boolean"},
                                                           {"time", "timestamptz"}};
    return kTypes.at(c.type);
}

// What goes to PostgreSQL; nothing: the column stays empty.
std::optional<std::string> checked(const Column& c, const json& row) {
    const auto wrong = [&](const std::string& why) { return Refused(400, c.title + ": " + why); };
    const auto it = row.find(c.name);
    const bool absent = it == row.end() || it->is_null() || (*it == "" && !c.required);
    if (absent) {
        if (c.required) {
            throw wrong("is required");
        }
        return c.key ? std::optional(std::string()) : std::nullopt;
    }
    if (c.type == "boolean") {
        if (!it->is_boolean()) {
            throw wrong("must be true or false");
        }
        return it->get<bool>() ? "true" : "false";
    }
    if (c.type == "integer" || c.type == "number") {
        if (!it->is_number() || (c.type == "integer" && !it->is_number_integer())) {
            throw wrong(c.type == "integer" ? "must be a whole number" : "must be a number");
        }
        if ((!c.minimum.is_null() && *it < c.minimum) ||
            (!c.maximum.is_null() && *it > c.maximum)) {
            throw wrong("must be from " + (c.minimum.is_null() ? "any" : c.minimum.dump()) +
                        " to " + (c.maximum.is_null() ? "any" : c.maximum.dump()));
        }
        return it->dump();
    }
    if (!it->is_string()) {
        throw wrong("must be a text");
    }
    const auto text = it->get<std::string>();
    if (c.type == "choice" && !c.values.contains(text)) {
        throw wrong("is none of the choices");
    }
    if (c.type == "time") {
        static const std::regex kTime(
            R"(\d{4}-\d\d-\d\dT\d\d:\d\d(:\d\d(\.\d{1,6})?)?(Z|[+-]\d\d:\d\d))");
        if (!std::regex_match(text, kTime)) {
            throw wrong("must be a date and time with its zone");
        }
    }
    // A long text would make std::regex use much stack.
    if (c.pattern && (text.size() > 1000 || !std::regex_match(text, *c.pattern))) {
        throw wrong("does not have the right form");
    }
    return text;
}

json row_of(const std::string& text) {
    return json::parse(text);
}

} // namespace

json FunctionTables::declared(const std::string& function) {
    auto out = json::array();
    for (const auto& table : all_tables()) {
        if (function.empty() || table.function == function) {
            out.push_back(table.declaration);
        }
    }
    return {{"tables", std::move(out)}};
}

template <class Work> auto FunctionTables::in_transaction(Work&& work) {
    if (conninfo_.empty()) {
        throw StoreUnavailable("function_tables_database_url is not set");
    }
    const std::scoped_lock lock(mutex_);
    try {
        if (!connection_) {
            connection_.emplace(conninfo_);
        }
        pqxx::work txn(connection_->live());
        return work(txn);
    } catch (const pqxx::broken_connection& e) {
        connection_.reset();
        throw StoreUnavailable(std::string("PostgreSQL: ") + e.what());
    } catch (const pqxx::sql_error& e) {
        const std::string state(e.sqlstate());
        if (state.starts_with("22") || state.starts_with("23")) { // data and constraints
            throw Refused(400, "a value does not fit (SQLSTATE " + state + ")");
        }
        throw StoreUnavailable("PostgreSQL: SQLSTATE " + state);
    }
}

bool FunctionTables::personal(const std::string& function, const std::string& table) {
    return table_of(function, table).personal;
}

json FunctionTables::rows(const std::string& function,
                          const std::string& name,
                          const std::string& find,
                          const json& after) {
    const auto& table = table_of(function, name);
    std::string keys, names, order, text;
    pqxx::params params;
    std::size_t number = 0;
    const auto next = [&](const std::string& value) {
        params.append(value);
        return "$" + std::to_string(++number);
    };
    for (const auto& c : table.columns) {
        text += (text.empty() ? "" : " || ' ' || ") + ("coalesce(t." + c.name + "::text, '')");
        if (!c.key) {
            continue;
        }
        names += (names.empty() ? "t." : ", t.") + c.name;
        order += (order.empty() ? "t." : ", t.") + c.name + (table.newest_first ? " DESC" : "");
        if (after.is_object()) {
            const auto value = checked(c, after);
            keys += (keys.empty() ? "" : ", ") + next(value.value_or("")) + "::" + sql_type(c);
        }
    }
    std::string where;
    if (!keys.empty()) {
        where = " WHERE (" + names + (table.newest_first ? ") < (" : ") > (") + keys + ")";
    }
    if (!find.empty()) {
        where += (where.empty() ? " WHERE " : " AND ") + ("position(lower(" + next(find)) +
                 ") in lower(" + text + ")) > 0";
    }
    return in_transaction([&](pqxx::work& txn) {
        json out{{"rows", json::array()}, {"more", false}};
        for (const auto& row :
             txn.exec("SELECT to_jsonb(t)::text FROM " + table.at + " t" + where + " ORDER BY " +
                          order + " LIMIT " + std::to_string(kPage + 1),
                      params)) {
            if (out["rows"].size() == kPage) {
                out["more"] = true;
                break;
            }
            out["rows"].push_back(row_of(row[0].as<std::string>()));
        }
        return out;
    });
}

json FunctionTables::history(const std::string& function, const std::string& name) {
    const auto& table = table_of(function, name);
    return in_transaction([&](pqxx::work& txn) {
        json out{{"changes", json::array()}};
        for (const auto& row :
             txn.exec("SELECT to_jsonb(c)::text FROM common.row_change c WHERE function = $1 AND"
                      " table_name = $2 ORDER BY id DESC LIMIT 200",
                      pqxx::params{table.function, table.name})) {
            out["changes"].push_back(row_of(row[0].as<std::string>()));
        }
        return out;
    });
}

json FunctionTables::change(const std::string& function,
                            const std::string& name,
                            const json& body) {
    const auto& table = table_of(function, name);
    if (!table.of_operator) {
        throw Refused(409, "the function writes this table itself");
    }
    const auto by = body.value("by", json());
    const auto reason = body.value("reason", json());
    if (!by.is_string() || by == "" || !reason.is_string() || reason == "") {
        throw Refused(400, "who and why are required");
    }
    const auto rows = body.value("rows", json::array());
    const auto remove = body.value("remove", json::array());
    if (!rows.is_array() || !remove.is_array() || rows.size() + remove.size() == 0 ||
        rows.size() + remove.size() > kMostChanges) {
        throw Refused(400, "1 to " + std::to_string(kMostChanges) + " rows are possible at once");
    }

    std::string columns, places, updates, keys, is_key;
    std::size_t number = 0;
    std::size_t key_number = 0;
    for (const auto& c : table.columns) {
        const auto place = "$" + std::to_string(++number) + "::" + sql_type(c);
        columns += c.name + ", ";
        places += place + ", ";
        if (c.key) {
            keys += (keys.empty() ? "" : ", ") + c.name;
            is_key += (is_key.empty() ? "t." : " AND t.") + c.name + " = $" +
                      std::to_string(++key_number) + "::" + sql_type(c);
        } else {
            updates += c.name + " = EXCLUDED." + c.name + ", ";
        }
    }
    const auto select = "SELECT to_jsonb(t)::text, revision FROM " + table.at + " t WHERE " +
                        is_key + " FOR UPDATE";
    const auto upsert = "INSERT INTO " + table.at + " AS t (" + columns +
                        "revision, changed_by, changed_at) VALUES (" + places + "1, $" +
                        std::to_string(number + 1) + ", now()) ON CONFLICT (" + keys +
                        ") DO UPDATE SET " + updates +
                        "revision = t.revision + 1, changed_by = EXCLUDED.changed_by,"
                        " changed_at = now() RETURNING to_jsonb(t)::text";
    const auto erase = "DELETE FROM " + table.at + " t WHERE " + is_key;

    return in_transaction([&](pqxx::work& txn) {
        std::size_t changed = 0;
        const auto one = [&](const json& row, bool gone) {
            if (!row.is_object()) {
                throw Refused(400, "a row must be an object");
            }
            for (const auto& [field, value] : row.items()) {
                if (field != "revision" &&
                    std::ranges::none_of(table.columns,
                                         [&](const Column& c) { return c.name == field; })) {
                    throw Refused(400, "there is no column " + field);
                }
            }
            pqxx::params key, values;
            json key_shown = json::object();
            for (const auto& c : table.columns) {
                if (c.key) {
                    const auto value = checked(c, row);
                    key.append(value);
                    key_shown[c.name] = value.value_or("");
                }
                if (!gone) {
                    values.append(checked(c, row));
                }
            }
            const auto found = txn.exec(select, key);
            const auto seen = row.value("revision", json());
            if (!seen.is_null() &&
                seen != (found.empty() ? json(0) : json(found[0][1].as<std::int64_t>()))) {
                throw Refused(409,
                              found.empty()     ? "the row is not there any more"
                              : seen == json(0) ? "there is such a row already: " + key_shown.dump()
                                                : "somebody else changed the row: read it again");
            }
            std::optional<std::string> before, after;
            if (!found.empty()) {
                before = found[0][0].as<std::string>();
            }
            if (gone) {
                if (found.empty()) {
                    return;
                }
                txn.exec(erase, key);
            } else {
                values.append(by.get<std::string>());
                after = txn.exec(upsert, values)[0][0].as<std::string>();
            }
            txn.exec("INSERT INTO common.row_change(function, table_name, row_key, row_before,"
                     " row_after, changed_by, reason)"
                     " VALUES ($1, $2, $3::jsonb, $4::jsonb, $5::jsonb, $6, $7)",
                     pqxx::params{table.function,
                                  table.name,
                                  key_shown.dump(),
                                  before,
                                  after,
                                  by.get<std::string>(),
                                  reason.get<std::string>()});
            ++changed;
        };
        // One change after the other: two with the same rows would wait for each other for ever.
        txn.exec("UPDATE common.table_version SET version = version + 1"
                 " WHERE function = $1 AND table_name = $2",
                 pqxx::params{table.function, table.name})
            .expect_columns(0);
        for (const auto& key : remove) {
            one(key, true);
        }
        for (std::size_t i = 0; i < rows.size(); ++i) {
            try {
                one(rows[i], false);
            } catch (const Refused& e) {
                throw Refused(e.status,
                              (rows.size() > 1 ? "row " + std::to_string(i + 1) + ": " : "") +
                                  e.what());
            }
        }
        txn.commit();
        return json{{"changed", changed}};
    });
}

} // namespace node_config
