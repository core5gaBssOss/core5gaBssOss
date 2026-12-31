#include "settings_tables.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <pqxx/pqxx>
#include <set>
#include <string_view>
#include <utility>

#include "nodes.hpp"
#include "tables_json.hpp"

namespace node_config {

using nlohmann::json;

namespace {

const json& tables_of(const std::string& component) {
    static const json all = json::parse(kTablesJson);
    static const json none;
    const auto it = all.find(component);
    return it == all.end() ? none : *it;
}

std::string schema_of(std::string component) {
    std::ranges::replace(component, '-', '_');
    return component;
}

constexpr std::string_view kSealed = "sealed:";

// A password by its name, or one inside an address: scheme://user:password@host.
bool is_secret(const std::string& name, const std::string& value) {
    const auto ends = [&name](std::string_view end) { return name.ends_with(end); };
    if (ends("password") || ends("secret") || value.starts_with(kSealed)) {
        return true;
    }
    const auto scheme = value.find("://");
    if (scheme == std::string::npos) {
        return value.find("password=") != std::string::npos;
    }
    const auto host = value.substr(scheme + 3, value.find_first_of("/?", scheme + 3) - scheme - 3);
    const auto at = host.rfind('@');
    return (at != std::string::npos && host.find(':') < at) ||
           value.find("password=") != std::string::npos;
}

std::string pointer(const json& path) {
    json::json_pointer out;
    for (const auto& key : path) {
        out.push_back(key.get<std::string>());
    }
    return out.to_string();
}

json path_of(const std::string& text) {
    std::vector<std::string> keys;
    for (json::json_pointer p(text); !p.empty(); p.pop_back()) {
        keys.push_back(p.back());
    }
    std::ranges::reverse(keys);
    return keys;
}

// One transaction with the rows of one node of one component.
class Rows {
public:
    Rows(pqxx::work& txn, const aka_crypto::KeyRing& ring, std::string node, std::string component)
        : txn_(txn), ring_(ring), node_(std::move(node)), component_(std::move(component)),
          schema_(schema_of(component_)), tables_(tables_of(component_)) {}

    std::string seal(const std::string& place, const std::string& value) const {
        const auto hex = ring_.seal(value, context(place));
        if (!hex) {
            throw std::runtime_error("a secret of " + node_ + " could not be sealed");
        }
        return std::string(kSealed) + ring_.current() + ":" + *hex;
    }

    void store(const json& settings) {
        txn_.exec("DELETE FROM " + schema_ + ".setting WHERE node = $1", pqxx::params{node_});
        insert("setting", {{"node", "text", node_}}, settings);
    }

    std::optional<json> load() {
        auto found = select("setting", "node = $1", pqxx::params{node_});
        return found.empty() ? std::nullopt : std::optional{std::move(found.front().second)};
    }

private:
    struct Cell {
        std::string column;
        std::string type;
        std::string value;
    };
    struct Row {
        std::string table;
        std::vector<Cell> cells;
        std::vector<std::pair<std::string, const json*>> inside;
    };
    using Fields = std::map<std::string, std::optional<std::string>>;

    std::string context(const std::string& place) const {
        return "settings/" + node_ + "/" + component_ + "/" + place;
    }

    void insert(const std::string& name, std::vector<Cell> cells, const json& value) {
        const auto& table = tables_.at(name);
        Row row{name, std::move(cells), {}};
        if (table.contains("value")) {
            hold(table.at("value"), name, value, row);
        } else {
            members(table.at("members"), value, row);
        }
        std::string columns;
        std::string places;
        pqxx::params values;
        int n = 0;
        for (const auto& cell : row.cells) {
            columns += (n == 0 ? "" : ", ") + cell.column;
            places += (n == 0 ? "$" : ", $") + std::to_string(n + 1) + "::" + cell.type;
            values.append(cell.value);
            ++n;
        }
        const auto id = txn_.exec("INSERT INTO " + schema_ + "." + name + " (" + columns +
                                      ") VALUES (" + places + ") RETURNING id",
                                  values)
                            .one_field()
                            .as<std::string>();
        for (const auto& [inner, content] : row.inside) {
            const auto how = tables_.at(inner).at("how").get<std::string>();
            const Cell parent{"parent_id", "bigint", id};
            if (how == "one") {
                insert(inner, {parent}, *content);
            } else if (how == "list") {
                int position = 0;
                for (const auto& one : *content) {
                    insert(
                        inner, {parent, {"position", "integer", std::to_string(position++)}}, one);
                }
            } else {
                for (const auto& [key, one] : content->items()) {
                    insert(inner, {parent, {"key", "text", key}}, one);
                }
            }
        }
    }

    void members(const json& known, const json& value, Row& row) {
        if (!value.is_object()) {
            throw Refused(400, row.table + ": an object is required");
        }
        for (const auto& [key, inside] : value.items()) {
            const auto it = known.find(key);
            if (it == known.end()) {
                throw Refused(400, key + ": not a setting of " + component_);
            }
            hold(*it, key, inside, row);
        }
    }

    void hold(const json& holder, const std::string& key, const json& value, Row& row) {
        if (holder.contains("text")) {
            return hold(holder.at(value.is_string() ? "text" : "other"), key, value, row);
        }
        if (holder.contains("column")) {
            const auto column = holder.at("column").get<std::string>();
            const auto type = holder.at("type").get<std::string>();
            const bool fits = type == "text"      ? value.is_string()
                              : type == "boolean" ? value.is_boolean()
                              : type == "jsonb"   ? true
                                                  : value.is_number();
            if (!fits) {
                throw Refused(400, key + ": " + type + " is required");
            }
            auto text = value.is_string() ? value.get<std::string>() : value.dump();
            if (type == "text" && (holder.contains("secret") || is_secret(key, text))) {
                text = seal(row.table + "." + column, text);
            }
            row.cells.push_back({column, type, std::move(text)});
            return;
        }
        row.cells.push_back({holder.at("set").get<std::string>(), "boolean", "true"});
        if (holder.contains("group")) {
            members(holder.at("group"), value, row);
            return;
        }
        const auto table = holder.at("table").get<std::string>();
        const bool list = tables_.at(table).at("how") == "list";
        if (list ? !value.is_array() : !value.is_object()) {
            throw Refused(400, key + (list ? ": a list is required" : ": an object is required"));
        }
        row.inside.emplace_back(table, &value);
    }

    std::vector<std::pair<std::string, json>>
    select(const std::string& name, const std::string& where, const pqxx::params& values) {
        const auto& table = tables_.at(name);
        const auto how = table.at("how").get<std::string>();
        const std::string order = how == "list" ? "position" : how == "map" ? "key" : "id";
        std::string columns = "id, " + order;
        for (const auto& [column, type] : table.at("columns").items()) {
            columns += ", " + column;
        }
        // The rows are read before the next statement of the transaction.
        const auto found = txn_.exec("SELECT " + columns + " FROM " + schema_ + "." + name +
                                         " WHERE " + where + " ORDER BY " + order,
                                     values);
        std::vector<std::pair<std::string, json>> out;
        for (const auto& row : found) {
            Fields fields{{"id", row[0].as<std::string>()}};
            int at = 2;
            for (const auto& [column, type] : table.at("columns").items()) {
                const auto field = row[at++];
                fields[column] =
                    field.is_null() ? std::nullopt : std::optional{field.as<std::string>()};
            }
            out.emplace_back(row[1].as<std::string>(),
                             table.contains("value") ? value(table.at("value"), name, fields)
                                                     : object(table.at("members"), name, fields));
        }
        return out;
    }

    static const json& form(const json& holder, const Fields& fields) {
        if (!holder.contains("text")) {
            return holder;
        }
        const auto& text = holder.at("text");
        return fields.at(text.at("column").get<std::string>()) ? text : holder.at("other");
    }

    json object(const json& known, const std::string& table, const Fields& fields) {
        auto out = json::object();
        for (const auto& [key, either] : known.items()) {
            const auto& holder = form(either, fields);
            const bool column = holder.contains("column");
            const auto& field = fields.at(holder.at(column ? "column" : "set").get<std::string>());
            if (field && (column || *field == "t")) {
                out[key] = value(holder, table, fields);
            }
        }
        return out;
    }

    json value(const json& either, const std::string& table, const Fields& fields) {
        const auto& holder = form(either, fields);
        if (holder.contains("column")) {
            const auto column = holder.at("column").get<std::string>();
            const auto type = holder.at("type").get<std::string>();
            const auto& text = fields.at(column).value();
            if (type == "boolean") {
                return text == "t";
            }
            if (type != "text") {
                return json::parse(text);
            }
            return text.starts_with(kSealed) ? json(opened(table + "." + column, text))
                                             : json(text);
        }
        if (holder.contains("group")) {
            return object(holder.at("group"), table, fields);
        }
        const auto inner = holder.at("table").get<std::string>();
        auto found = select(inner, "parent_id = $1::bigint", pqxx::params{fields.at("id").value()});
        const auto how = tables_.at(inner).at("how").get<std::string>();
        if (how == "one") {
            return found.at(0).second;
        }
        auto out = how == "map" ? json::object() : json::array();
        for (auto& [key, one] : found) {
            if (how == "map") {
                out[key] = std::move(one);
            } else {
                out.push_back(std::move(one));
            }
        }
        return out;
    }

    std::string opened(const std::string& place, const std::string& text) const {
        const auto id =
            text.substr(kSealed.size(), text.find(':', kSealed.size()) - kSealed.size());
        const auto plain =
            ring_.open(id, text.substr(kSealed.size() + id.size() + 1), context(place));
        if (!plain) {
            throw std::runtime_error("a secret of " + node_ +
                                     " does not open with any key of the key file");
        }
        return *plain;
    }

    pqxx::work& txn_;
    const aka_crypto::KeyRing& ring_;
    std::string node_;
    std::string component_;
    std::string schema_;
    const json& tables_;
};

// The names of the settings of a component that are credentials.
void credentials(const json& at, std::set<std::string>& out) {
    if (at.is_object()) {
        for (const auto& [key, inside] : at.items()) {
            if (inside.is_object() && inside.contains("secret")) {
                out.insert(key);
            }
            credentials(inside, out);
        }
    }
}

// Whether a value has a secret in it, whatever its depth.
bool has_secret(const std::set<std::string>& names, const std::string& name, const json& value) {
    if (value.is_string()) {
        return names.contains(name) || is_secret(name, value.get_ref<const std::string&>());
    }
    if (value.is_structured()) {
        for (const auto& [key, inside] : value.items()) {
            if (has_secret(names, value.is_array() ? name : key, inside)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

std::string sha256_hex(const std::string& text) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(text.data(), text.size(), digest.data(), &size, EVP_sha256(), nullptr) != 1) {
        throw std::runtime_error("SHA-256 failed");
    }
    std::string out;
    for (unsigned int i = 0; i < size; ++i) {
        constexpr std::string_view kDigits = "0123456789abcdef";
        out += kDigits[digest[i] >> 4U];
        out += kDigits[digest[i] & 0xFU];
    }
    return out;
}

SettingsTables::SettingsTables(std::string conninfo, aka_crypto::KeyRing ring)
    : conninfo_(std::move(conninfo)), ring_(std::move(ring)) {}

bool SettingsTables::has(const std::string& component) {
    return !tables_of(component).is_null();
}

template <class Work> auto SettingsTables::in_transaction(Work&& work) {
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
        // Class 22 (data) and 23 (constraints): the value. Its text may have the value in it.
        const std::string state(e.sqlstate());
        if (state.starts_with("22") || state.starts_with("23")) {
            throw Refused(400, "a value has no place in the tables (SQLSTATE " + state + ")");
        }
        throw StoreUnavailable("PostgreSQL: SQLSTATE " + state);
    }
}

std::map<std::string, SettingsTables::Kept> SettingsTables::nodes() {
    return in_transaction([](pqxx::work& txn) {
        std::map<std::string, Kept> out;
        for (const auto& row :
             txn.exec("SELECT node, version, delivered_sha256 FROM common.node")) {
            out[row[0].as<std::string>()] = {row[1].as<std::int64_t>(), row[2].as<std::string>()};
        }
        return out;
    });
}

std::optional<json> SettingsTables::changes(const std::string& node) {
    return in_transaction([&](pqxx::work& txn) -> std::optional<json> {
        const auto found = txn.exec("SELECT component, version, changed_by, changed_at_ms"
                                    " FROM common.node WHERE node = $1",
                                    pqxx::params{node});
        if (found.empty()) {
            return std::nullopt;
        }
        const auto component = found[0][0].as<std::string>();
        auto out = json{{"component", component},
                        {"version", found[0][1].as<std::int64_t>()},
                        {"by", found[0][2].as<std::string>()},
                        {"at", found[0][3].as<std::int64_t>()},
                        {"changes", json::array()}};
        const auto settings = Rows(txn, ring_, node, component).load();
        if (!settings) {
            return std::nullopt;
        }
        for (const auto& row :
             txn.exec("SELECT path FROM common.operator_change WHERE node = $1 ORDER BY path",
                      pqxx::params{node})) {
            const auto path = row[0].as<std::string>();
            auto change = json{{"path", path_of(path)}};
            if (const json::json_pointer at(path); settings->contains(at)) {
                change["value"] = settings->at(at);
            }
            out["changes"].push_back(std::move(change));
        }
        return out;
    });
}

json SettingsTables::history(const std::string& node) {
    return in_transaction([&](pqxx::work& txn) {
        auto out = json::array();
        const auto shown = [](const auto& field) -> json {
            const auto text = field.template as<std::string>();
            return text.starts_with(kSealed) ? json{{"secret", true}}
                                             : json{{"value", json::parse(text)}};
        };
        std::string last;
        for (const auto& row :
             txn.exec("SELECT h.id, h.version, (extract(epoch FROM h.at) * 1000)::bigint,"
                      " h.changed_by, h.reason, c.path, c.old_value, c.new_value"
                      " FROM (SELECT * FROM common.history WHERE node = $1"
                      " ORDER BY id DESC LIMIT 200) h"
                      " LEFT JOIN common.history_change c ON c.history_id = h.id"
                      " ORDER BY h.id DESC, c.path",
                      pqxx::params{node})) {
            if (row[0].as<std::string>() != last) {
                last = row[0].as<std::string>();
                out.push_back({{"version", row[1].as<std::int64_t>()},
                               {"at", row[2].as<std::int64_t>()},
                               {"by", row[3].as<std::string>()},
                               {"reason", row[4].as<std::string>()},
                               {"changes", json::array()}});
            }
            if (!row[5].is_null()) {
                auto change = json{{"path", path_of(row[5].as<std::string>())}};
                if (!row[6].is_null()) {
                    change["old"] = shown(row[6]);
                }
                if (!row[7].is_null()) {
                    change["new"] = shown(row[7]);
                }
                out.back()["changes"].push_back(std::move(change));
            }
        }
        return out;
    });
}

void SettingsTables::save(const std::string& node,
                          const json& document,
                          const json& given,
                          std::int64_t before,
                          const std::string& delivered,
                          Reason reason) {
    const auto component = document.at("component").get<std::string>();
    if (!has(component)) {
        throw std::logic_error("no tables for " + component);
    }
    // A comment of a settings file ("//") is no setting.
    auto settings = given;
    std::erase_if(settings.get_ref<json::object_t&>(),
                  [](const auto& entry) { return entry.first.starts_with("//"); });
    in_transaction([&](pqxx::work& txn) {
        const auto version = document.at("version").get<std::int64_t>();
        const auto by = document.at("by").get<std::string>();
        txn.exec("INSERT INTO common.node VALUES ($1, $2, -1, '', 0, '') ON CONFLICT DO NOTHING",
                 pqxx::params{node, component});
        // The lock: the instances of node-config write a node one after the other.
        const auto now =
            txn.exec("SELECT version, component FROM common.node WHERE node = $1 FOR UPDATE",
                     pqxx::params{node})
                .one_row();
        const auto kept = now[0].as<std::int64_t>();
        if (kept > before) {
            throw Refused(409, "the settings were changed in the meantime");
        }
        Rows rows(txn, ring_, node, component);
        std::optional<json> old;
        if (now[1].as<std::string>() == component) {
            old = rows.load();
        } else {
            txn.exec("DELETE FROM " + schema_of(now[1].as<std::string>()) +
                         ".setting WHERE node = $1",
                     pqxx::params{node});
        }
        txn.exec(
            "UPDATE common.node SET component = $2, version = $3, changed_by = $4,"
            " changed_at_ms = $5, delivered_sha256 = $6 WHERE node = $1",
            pqxx::params{
                node, component, version, by, document.at("at").get<std::int64_t>(), delivered});
        rows.store(settings);
        txn.exec("DELETE FROM common.operator_change WHERE node = $1", pqxx::params{node});
        for (const auto& change : document.at("changes")) {
            txn.exec("INSERT INTO common.operator_change VALUES ($1, $2)",
                     pqxx::params{node, pointer(change.at("path"))});
        }
        const auto differences = old ? changes_between(*old, settings) : json(json::array());
        if (!old || kept != version || !differences.empty()) {
            const auto id =
                txn.exec("INSERT INTO common.history (node, version, changed_by, reason)"
                         " VALUES ($1, $2, $3, $4) RETURNING id",
                         pqxx::params{node,
                                      version,
                                      reason == Reason::Operator ? by : std::string{},
                                      reason == Reason::Operator ? "operator" : "program"})
                    .one_field()
                    .as<std::int64_t>();
            std::set<std::string> names;
            credentials(tables_of(component), names);
            for (const auto& change : differences) {
                const auto path = pointer(change.at("path"));
                const auto name = change.at("path").back().get<std::string>();
                const auto text = [&](const json& value) {
                    return has_secret(names, name, value) ? rows.seal("history", value.dump())
                                                          : value.dump();
                };
                const json::json_pointer at(path);
                std::optional<std::string> was;
                std::optional<std::string> is;
                if (old->contains(at)) {
                    was = text(old->at(at));
                }
                if (change.contains("value")) {
                    is = text(change.at("value"));
                }
                txn.exec("INSERT INTO common.history_change VALUES ($1, $2, $3, $4)",
                         pqxx::params{id, path, was, is});
            }
        }
        if (rows.load() != settings) {
            throw Refused(400, "the settings do not come back from the tables as they are");
        }
        txn.commit();
        return true;
    });
}

} // namespace node_config
