#include "database_view.hpp"

#include <cstdint>
#include <memory>
#include <mysql.h>
#include <optional>
#include <pqxx/pqxx>
#include <string_view>

namespace oam_gui_bff {

using nlohmann::json;

namespace {

// Each statement gives one JSON text, so a figure that is added here needs no other code.
constexpr const char* kServer = R"SQL(
SELECT json_build_object(
  'version', current_setting('server_version'),
  'leads', NOT pg_is_in_recovery(),
  'started', pg_postmaster_start_time(),
  'bytes', pg_database_size(current_database()),
  'connections', (SELECT count(*) FROM pg_stat_activity WHERE backend_type = 'client backend'),
  'connectionsMost', current_setting('max_connections')::int,
  'committed', d.xact_commit, 'rolledBack', d.xact_rollback, 'deadlocks', d.deadlocks,
  'temporaryBytes', d.temp_bytes,
  'fromMemoryPercent', round(100.0 * d.blks_hit / nullif(d.blks_hit + d.blks_read, 0), 2),
  'standbys', (SELECT coalesce(json_agg(json_build_object(
      'name', application_name, 'state', state, 'sync', sync_state,
      'behindMs', round(1000 * extract(epoch FROM coalesce(replay_lag, '0'::interval)))) ORDER BY application_name), '[]')
    FROM pg_stat_replication)) AS answer
FROM pg_stat_database d WHERE d.datname = current_database())SQL";

// $1: the login of the function, for the rights that it has. Partitions are added up in their
// table.
constexpr const char* kTables = R"SQL(
SELECT coalesce(json_agg(t ORDER BY t."schema", t."name"), '[]') AS answer FROM (
  SELECT n.nspname AS "schema", c.relname AS "name", obj_description(c.oid, 'pg_class') AS "about",
    p.parts AS "partitions",
    CASE WHEN p.parts > 0 THEN p.rows ELSE greatest(c.reltuples, 0) END::bigint AS "rows",
    CASE WHEN p.parts > 0 THEN p.bytes ELSE pg_table_size(c.oid) END::bigint AS "bytes",
    CASE WHEN p.parts > 0 THEN p.index_bytes ELSE pg_indexes_size(c.oid) END::bigint AS "indexBytes",
    (SELECT count(*) FROM pg_attribute a WHERE a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped) AS "columns",
    s.n_dead_tup AS "deadRows", s.seq_scan AS "fullScans", s.idx_scan AS "indexScans",
    s.n_tup_ins AS "inserted", s.n_tup_upd AS "updated", s.n_tup_del AS "deleted",
    greatest(s.last_vacuum, s.last_autovacuum) AS "vacuumed", greatest(s.last_analyze, s.last_autoanalyze) AS "analyzed",
    CASE WHEN EXISTS (SELECT 1 FROM pg_roles WHERE rolname = $1) THEN
      (SELECT coalesce(json_agg(r.name), '[]') FROM unnest(ARRAY['SELECT', 'INSERT', 'UPDATE', 'DELETE']) AS r(name)
       WHERE has_schema_privilege($1, n.oid, 'USAGE') AND has_table_privilege($1, c.oid, r.name)) ELSE '[]' END AS "rights"
  FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace
  LEFT JOIN pg_stat_all_tables s ON s.relid = c.oid
  CROSS JOIN LATERAL (SELECT count(*) AS parts, sum(greatest(x.reltuples, 0)) AS rows, sum(pg_table_size(x.oid)) AS bytes,
      sum(pg_indexes_size(x.oid)) AS index_bytes
    FROM pg_partition_tree(c.oid) q JOIN pg_class x ON x.oid = q.relid WHERE q.isleaf) p
  WHERE c.relkind IN ('r', 'p') AND NOT c.relispartition AND n.nspname NOT IN ('pg_catalog', 'information_schema')) t)SQL";

// What may hold a password or a command of the administrator stays with the administrator.
constexpr const char* kSettings = R"SQL(
SELECT coalesce(json_agg(json_build_object('name', name, 'value', setting, 'unit', unit, 'default', boot_val,
    'category', category, 'about', short_desc, 'from', source,
    'takesEffect', CASE WHEN context = 'postmaster' THEN 'restart' WHEN context = 'internal' THEN 'never' ELSE 'at once' END,
    'waitsForRestart', pending_restart) ORDER BY category, name), '[]') AS answer
FROM pg_settings WHERE name !~ '(conninfo|_command|passphrase|krb_server_keyfile)')SQL";

constexpr const char* kSessions = R"SQL(
SELECT coalesce(json_agg(json_build_object('login', usename, 'program', application_name, 'from', client_addr,
    'state', state, 'since', state_change, 'transactionSince', xact_start, 'waitsFor', wait_event_type,
    'blockedBy', cardinality(pg_blocking_pids(pid))) ORDER BY usename, backend_start), '[]') AS answer
FROM pg_stat_activity WHERE datname = current_database() AND pid <> pg_backend_pid())SQL";

// $1 the schema, $2 the table.
constexpr const char* kTable = R"SQL(
SELECT json_build_object('about', obj_description(c.oid, 'pg_class'),
  'columns', (SELECT coalesce(json_agg(json_build_object('name', a.attname, 'type', format_type(a.atttypid, a.atttypmod),
      'required', a.attnotnull, 'default', pg_get_expr(d.adbin, d.adrelid), 'about', col_description(c.oid, a.attnum),
      'key', EXISTS (SELECT 1 FROM pg_index i WHERE i.indrelid = c.oid AND i.indisprimary AND a.attnum = ANY (i.indkey)))
      ORDER BY a.attnum), '[]')
    FROM pg_attribute a LEFT JOIN pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum
    WHERE a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped),
  'indexes', (SELECT coalesce(json_agg(json_build_object('name', x.relname, 'definition', pg_get_indexdef(i.indexrelid),
      'unique', i.indisunique, 'valid', i.indisvalid, 'bytes', pg_relation_size(x.oid),
      'used', pg_stat_get_numscans(x.oid)) ORDER BY x.relname), '[]')
    FROM pg_index i JOIN pg_class x ON x.oid = i.indexrelid WHERE i.indrelid = c.oid),
  'rules', (SELECT coalesce(json_agg(json_build_object('name', k.conname, 'kind', CASE k.contype WHEN 'p' THEN 'primary key'
      WHEN 'f' THEN 'foreign key' WHEN 'u' THEN 'unique' WHEN 'c' THEN 'check' ELSE k.contype::text END,
      'definition', pg_get_constraintdef(k.oid)) ORDER BY k.contype, k.conname), '[]')
    FROM pg_constraint k WHERE k.conrelid = c.oid),
  'partitions', (SELECT coalesce(json_agg(json_build_object('name', p.relname, 'holds', pg_get_expr(p.relpartbound, p.oid),
      'rows', greatest(p.reltuples, 0)::bigint, 'bytes', pg_total_relation_size(p.oid)) ORDER BY p.relname), '[]')
    FROM pg_inherits h JOIN pg_class p ON p.oid = h.inhrelid WHERE h.inhparent = c.oid)) AS answer
FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace
WHERE n.nspname = $1 AND c.relname = $2 AND c.relkind IN ('r', 'p')
  AND n.nspname NOT IN ('pg_catalog', 'information_schema'))SQL";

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

json doris_overview(const nf_config::Database& database, const json& settings) {
    Doris doris(database, settings);
    auto tables = doris.ask("SELECT t.TABLE_SCHEMA AS `schema`, t.TABLE_NAME AS `name`, "
                            "t.TABLE_COMMENT AS `about`, t.TABLE_ROWS AS `rows`, "
                            "t.DATA_LENGTH AS `bytes`, t.INDEX_LENGTH AS `indexBytes`, (SELECT "
                            "count(*) FROM columns c WHERE c.TABLE_SCHEMA = "
                            "t.TABLE_SCHEMA AND c.TABLE_NAME = t.TABLE_NAME) AS `columns` FROM "
                            "tables t WHERE t.TABLE_SCHEMA = " +
                                doris.quoted(database.name) +
                                " AND t.TABLE_TYPE = 'BASE TABLE' ORDER BY t.TABLE_NAME",
                            " rows bytes indexBytes columns ");
    std::int64_t bytes = 0;
    for (const auto& t : tables)
        bytes += t.at("bytes").is_number() ? t.at("bytes").get<std::int64_t>() : 0;
    json shown = json::array();
    for (const auto& v : doris.ask("SHOW VARIABLES")) {
        const auto name = v.value("Variable_name", "");
        if (name.find("password") == std::string::npos && name.find("secret") == std::string::npos)
            shown.push_back({{"name", name},
                             {"value", v.value("Value", "")},
                             {"default", v.value("Default_Value", "")},
                             {"category", "Variables of a session"}});
    }
    const auto version = doris.ask("SELECT @@version_comment AS v");
    return {
        {"kind", database.kind},
        {"server", {{"version", version.empty() ? json("") : version[0]["v"]}, {"bytes", bytes}}},
        {"tables", std::move(tables)},
        {"settings", std::move(shown)},
        {"sessions", json::array()}};
}

json doris_table(const nf_config::Database& database,
                 const json& settings,
                 const std::string& table) {
    Doris doris(database, settings);
    const auto where = " WHERE TABLE_SCHEMA = " + doris.quoted(database.name) +
                       " AND TABLE_NAME = " + doris.quoted(table);
    auto columns =
        doris.ask("SELECT COLUMN_NAME AS `name`, COLUMN_TYPE AS `type`, IS_NULLABLE AS `empty`, "
                  "COLUMN_DEFAULT AS `default`, COLUMN_COMMENT AS `about`, COLUMN_KEY AS `is` "
                  "FROM columns" +
                  where + " ORDER BY ORDINAL_POSITION");
    if (columns.empty())
        return nullptr;
    for (auto& c : columns) {
        c["required"] = c.at("empty") == "NO";
        c["key"] = c.at("is").is_string() && !c.at("is").get<std::string>().empty();
        c.erase("empty");
        c.erase("is");
    }
    auto partitions =
        doris.ask("SELECT PARTITION_NAME AS `name`, PARTITION_DESCRIPTION AS `holds`, TABLE_ROWS "
                  "AS `rows`, DATA_LENGTH AS `bytes` FROM partitions" +
                      where + " ORDER BY PARTITION_NAME",
                  " rows bytes ");
    return {{"columns", std::move(columns)},
            {"indexes", json::array()},
            {"rules", json::array()},
            {"partitions", std::move(partitions)}};
}

} // namespace

json database_overview(const nf_config::Database& database,
                       const json& settings,
                       const std::string& own_url) {
    if (database.kind == "Doris")
        return doris_overview(database, settings);
    if (database.kind != "PostgreSQL")
        throw DatabaseUnavailable("Valkey has no tables: it holds the state of the function in "
                                  "memory, under names.");
    Postgres postgres(database, own_url);
    return {{"kind", database.kind},
            {"server", postgres.ask(kServer)},
            {"tables", postgres.ask(kTables, database.user)},
            {"settings", postgres.ask(kSettings)},
            {"sessions", postgres.ask(kSessions)}};
}

json database_table(const nf_config::Database& database,
                    const json& settings,
                    const std::string& own_url,
                    const std::string& table) {
    if (database.kind == "Doris")
        return doris_table(database, settings, table);
    const auto dot = table.find('.');
    if (database.kind != "PostgreSQL" || dot == std::string::npos)
        return nullptr;
    return Postgres(database, own_url).ask(kTable, table.substr(0, dot), table.substr(dot + 1));
}

} // namespace oam_gui_bff
