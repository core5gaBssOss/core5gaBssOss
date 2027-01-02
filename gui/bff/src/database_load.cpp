#include "database_load.hpp"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <vector>

#include "database_clients.hpp"

namespace oam_gui_bff {

namespace {

constexpr const char* kPulse = R"SQL(
SELECT json_build_object('at', round(1000 * extract(epoch FROM clock_timestamp()))::bigint,
  'counters', json_build_object(
    'transactions', d.xact_commit + d.xact_rollback, 'rolledBack', d.xact_rollback,
    'rowsRead', d.tup_returned, 'rowsAdded', d.tup_inserted, 'rowsChanged', d.tup_updated, 'rowsDeleted', d.tup_deleted,
    'blocksFromMemory', d.blks_hit, 'blocksFromDisk', d.blks_read, 'temporaryBytes', d.temp_bytes,
    'deadlocks', d.deadlocks, 'busyMs', round(d.active_time), 'logBytes', (SELECT wal_bytes FROM pg_stat_wal)),
  'now', (SELECT json_build_object(
      'connections', count(*), 'connectionsMost', current_setting('max_connections')::int,
      'active', count(*) FILTER (WHERE datname = d.datname AND state = 'active' AND pid <> pg_backend_pid()),
      'waiting', count(*) FILTER (WHERE datname = d.datname AND state = 'active' AND wait_event_type = 'Lock'),
      'idleInTransaction', count(*) FILTER (WHERE datname = d.datname AND state LIKE 'idle in transaction%'),
      'longestStatementSeconds', coalesce(round(extract(epoch FROM max(clock_timestamp() - query_start)
          FILTER (WHERE datname = d.datname AND state = 'active' AND pid <> pg_backend_pid()))::numeric, 1), 0),
      'longestTransactionSeconds', coalesce(round(extract(epoch FROM max(clock_timestamp() - xact_start)
          FILTER (WHERE datname = d.datname AND pid <> pg_backend_pid()))::numeric, 1), 0))
    FROM pg_stat_activity WHERE backend_type = 'client backend')) AS answer
FROM pg_stat_database d WHERE d.datname = current_database())SQL";

// The rest of what the rules ask for. to_jsonb: the columns of pg_stat_bgwriter differ between
// versions.
constexpr const char* kFacts = R"SQL(
SELECT json_build_object(
  'countedSince', d.stats_reset, 'leads', NOT pg_is_in_recovery(), 'bytes', pg_database_size(current_database()),
  'standbys', (SELECT count(*) FROM pg_stat_replication),
  'behindMs', (SELECT coalesce(max(round(1000 * extract(epoch FROM replay_lag))), 0) FROM pg_stat_replication),
  'oldestRowAge', (SELECT age(datfrozenxid) FROM pg_database WHERE datname = current_database()),
  'background', (SELECT to_jsonb(b) FROM pg_stat_bgwriter b),
  'waitForRestart', (SELECT coalesce(json_agg(name ORDER BY name), '[]') FROM pg_settings WHERE pending_restart),
  'settings', (SELECT json_object_agg(name, current_setting(name)) FROM pg_settings
    WHERE name IN ('shared_buffers', 'work_mem', 'max_wal_size', 'autovacuum', 'effective_cache_size')),
  'waits', (SELECT coalesce(json_agg(json_build_object('kind', kind, 'event', event, 'sessions', n) ORDER BY n DESC), '[]') FROM (
      SELECT wait_event_type AS kind, wait_event AS event, count(*) AS n FROM pg_stat_activity
      WHERE datname = current_database() AND state = 'active' AND wait_event IS NOT NULL AND pid <> pg_backend_pid()
      GROUP BY 1, 2) w),
  'blocked', (SELECT coalesce(json_agg(json_build_object('login', usename, 'program', application_name,
      'seconds', round(extract(epoch FROM clock_timestamp() - query_start)::numeric, 1),
      'by', (SELECT string_agg(DISTINCT coalesce(nullif(b.application_name, ''), b.usename::text), ', ')
             FROM pg_stat_activity b WHERE b.pid = ANY (pg_blocking_pids(a.pid))))), '[]')
    FROM pg_stat_activity a WHERE datname = current_database() AND cardinality(pg_blocking_pids(pid)) > 0)) AS answer
FROM pg_stat_database d WHERE d.datname = current_database())SQL";

constexpr const char* kTables = R"SQL(
SELECT coalesce(json_agg(t ORDER BY t."rowsReadInFull" + t."readByIndex" + t."written" DESC), '[]') AS answer FROM (
  SELECT quote_ident(s.schemaname) || '.' || quote_ident(s.relname) AS "name", pg_table_size(s.relid) AS "bytes",
    greatest(c.reltuples, 0)::bigint AS "rows", s.seq_scan AS "fullReads", s.seq_tup_read AS "rowsReadInFull",
    coalesce(s.idx_scan, 0) AS "readByIndex", s.n_tup_ins + s.n_tup_upd + s.n_tup_del AS "written",
    s.n_tup_upd AS "changed", s.n_tup_hot_upd AS "changedInPlace", s.n_dead_tup AS "deadRows",
    greatest(s.last_vacuum, s.last_autovacuum) AS "vacuumed", greatest(s.last_analyze, s.last_autoanalyze) AS "analyzed",
    round(100.0 * io.heap_blks_hit / nullif(io.heap_blks_hit + io.heap_blks_read, 0), 1) AS "fromMemoryPercent"
  FROM pg_stat_user_tables s JOIN pg_class c ON c.oid = s.relid JOIN pg_statio_user_tables io ON io.relid = s.relid
  ORDER BY s.seq_tup_read + coalesce(s.idx_scan, 0) + s.n_tup_ins + s.n_tup_upd + s.n_tup_del DESC LIMIT 300) t)SQL";

// An index that enforces a rule is never "not used". Of two equal ones the later is the double.
constexpr const char* kIndexes = R"SQL(
SELECT json_build_object(
  'unused', (SELECT coalesce(json_agg(json_build_object('name', quote_ident(s.schemaname) || '.' || quote_ident(s.indexrelname),
      'table', s.relname, 'bytes', pg_relation_size(s.indexrelid)) ORDER BY pg_relation_size(s.indexrelid) DESC), '[]')
    FROM pg_stat_user_indexes s JOIN pg_index i USING (indexrelid) JOIN pg_class c ON c.oid = i.indexrelid
    WHERE s.idx_scan = 0 AND NOT i.indisunique AND i.indisvalid AND NOT c.relispartition),
  'double', (SELECT coalesce(json_agg(json_build_object('name', b.indexrelid::regclass::text, 'same', a.indexrelid::regclass::text,
      'bytes', pg_relation_size(b.indexrelid))), '[]')
    FROM pg_index a JOIN pg_index b ON a.indrelid = b.indrelid AND a.indexrelid < b.indexrelid AND a.indkey = b.indkey
      AND a.indclass = b.indclass AND a.indoption = b.indoption AND a.indcollation = b.indcollation
      AND a.indpred IS NOT DISTINCT FROM b.indpred AND a.indexprs IS NOT DISTINCT FROM b.indexprs
    JOIN pg_class c ON c.oid = b.indexrelid JOIN pg_class t ON t.oid = b.indrelid JOIN pg_namespace n ON n.oid = t.relnamespace
    WHERE NOT b.indisunique AND NOT c.relispartition AND n.nspname NOT IN ('pg_catalog', 'information_schema', 'pg_toast')),
  'broken', (SELECT coalesce(json_agg(indexrelid::regclass::text), '[]') FROM pg_index WHERE NOT indisvalid),
  'missing', (SELECT coalesce(json_agg(json_build_object('table', k.conrelid::regclass::text, 'rule', k.conname,
      'columns', (SELECT string_agg(quote_ident(a.attname), ', ' ORDER BY p.n) FROM unnest(k.conkey) WITH ORDINALITY p(num, n)
        JOIN pg_attribute a ON a.attrelid = k.conrelid AND a.attnum = p.num), 'rows', c.reltuples::bigint)), '[]')
    FROM pg_constraint k JOIN pg_class c ON c.oid = k.conrelid
    WHERE k.contype = 'f' AND k.conparentid = 0 AND c.reltuples > 10000 AND NOT EXISTS (SELECT 1 FROM pg_index i
      WHERE i.indrelid = k.conrelid AND i.indisvalid
        AND (string_to_array(i.indkey::text, ' ')::int2[])[1:cardinality(k.conkey)] @> k.conkey))) AS answer)SQL";

// Asked in the console's own database, where the extension is; it counts for the whole server.
constexpr const char* kStatements = R"SQL(
SELECT coalesce(json_agg(s), '[]') AS answer FROM (
  SELECT left(s.query, 4000) AS "text", r.rolname AS "login", s.calls AS "calls", round(s.total_exec_time::numeric, 1) AS "totalMs",
    round(s.mean_exec_time::numeric, 3) AS "meanMs", round(s.max_exec_time::numeric, 1) AS "mostMs", s.rows AS "rows",
    round(100.0 * s.shared_blks_hit / nullif(s.shared_blks_hit + s.shared_blks_read, 0), 1) AS "fromMemoryPercent",
    s.temp_blks_written * 8192 AS "temporaryBytes",
    round((100 * s.total_exec_time / nullif(sum(s.total_exec_time) OVER (), 0))::numeric, 1) AS "sharePercent"
  FROM public.pg_stat_statements s JOIN pg_database d ON d.oid = s.dbid LEFT JOIN pg_roles r ON r.oid = s.userid
  WHERE d.datname = $1 AND r.rolname IS DISTINCT FROM current_user
  ORDER BY s.total_exec_time DESC LIMIT 50) s)SQL";

double number(const json& of, const char* key, double otherwise = 0.0) {
    const auto it = of.find(key);
    return it != of.end() && it->is_number() ? it->get<double>() : otherwise;
}

json statements_of(const nf_config::Database& database, const std::string& own_url) {
    const auto own = nf_config::database_of_url("iam_database_url", own_url);
    try {
        auto list = Postgres(*own, own_url).ask(kStatements, database.name);
        for (auto& s : list)
            s["text"] = without_values(s.at("text").get<std::string>(), "'");
        return {{"on", true}, {"list", std::move(list)}};
    } catch (const DatabaseUnavailable&) {
        return {{"on", false}, {"list", json::array()}};
    }
}

// The audit log of Doris has a row for each statement, a minute after it at the latest.
constexpr const char* kAudit =
    "FROM __internal_schema.audit_log WHERE `time` > now() - INTERVAL 1 HOUR AND db = ";

json doris_load(const nf_config::Database& database, const json& settings) {
    Doris doris(database, settings);
    const auto name = doris.quoted(database.name);
    json out{{"kind", "Doris"}, {"waits", json::array()}, {"blocked", json::array()}};
    out["servers"] = json::array();
    const auto text = [](const json& row, const char* key) {
        const auto it = row.find(key);
        return it != row.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const auto percent = [&](const json& row, const char* key) {
        const auto value = text(row, key);
        return value.empty() ? 0.0 : std::strtod(value.c_str(), nullptr);
    };
    for (const auto& f : doris.ask("SHOW FRONTENDS"))
        out["servers"].push_back(
            {{"name", text(f, "Host")},
             {"role", text(f, "IsMaster") == "true" ? "plans, leads" : "plans"},
             {"alive", text(f, "Alive") == "true"},
             {"since", text(f, "LastStartTime")}});
    for (const auto& b : doris.ask("SHOW BACKENDS"))
        out["servers"].push_back({{"name", text(b, "Host")},
                                  {"role", "stores and computes"},
                                  {"alive", text(b, "Alive") == "true"},
                                  {"since", text(b, "LastStartTime")},
                                  {"diskPercent", percent(b, "MaxDiskUsedPct")},
                                  {"data", text(b, "DataUsedCapacity")},
                                  {"free", text(b, "AvailCapacity")},
                                  {"memory", text(b, "Memory")},
                                  {"processors", percent(b, "CpuCores")},
                                  {"pieces", percent(b, "TabletNum")},
                                  {"tasks", percent(b, "RunningTasks")}});
    out["tables"] = doris.ask(
        "SELECT t.TABLE_NAME AS `name`, t.TABLE_ROWS AS `rows`, t.DATA_LENGTH AS `bytes`, "
        "coalesce(x.pieces, 0) AS `pieces`, coalesce(x.versions, 0) AS `versionsMost`, "
        "coalesce(x.partitions, 0) AS `partitions` FROM information_schema.tables t LEFT JOIN "
        "(SELECT p.TABLE_NAME AS n, count(*) AS pieces, max(b.VERSION_COUNT) AS versions, "
        "count(DISTINCT p.PARTITION_ID) AS partitions FROM information_schema.backend_tablets b "
        "JOIN information_schema.partitions p ON p.PARTITION_ID = b.PARTITION_ID WHERE "
        "p.TABLE_SCHEMA = " +
            name + " GROUP BY p.TABLE_NAME) x ON x.n = t.TABLE_NAME WHERE t.TABLE_SCHEMA = " +
            name + " AND t.TABLE_TYPE = 'BASE TABLE' ORDER BY t.DATA_LENGTH DESC",
        " rows bytes pieces versionsMost partitions ");
    try {
        out["history"] = doris.ask(
            "SELECT unix_timestamp(date_trunc(`time`, 'minute')) * 1000 AS `at`, count(*) AS "
            "`statements`, "
            "round(avg(query_time), 1) AS `meanMs`, round(percentile_approx(query_time, 0.95), 1) "
            "AS `slowMs`, max(query_time) AS `mostMs`, sum(scan_rows) AS `rowsRead`, "
            "sum(scan_bytes) "
            "AS `bytesRead`, sum(if(state = 'ERR', 1, 0)) AS `failed` " +
                std::string(kAudit) + name + " GROUP BY 1 ORDER BY 1",
            " at statements meanMs slowMs mostMs rowsRead bytesRead failed ");
        // Grouped here and not in the server: two that differ only in their values are one.
        std::map<std::string, json> kinds;
        double all = 0;
        for (const auto& s : doris.ask(
                 "SELECT left(stmt, 4000) AS `text`, `user` AS `login`, count(*) AS `calls`, "
                 "sum(query_time) AS `totalMs`, max(query_time) AS `mostMs`, sum(return_rows) AS "
                 "`rows`, sum(scan_rows) AS `rowsRead`, max(peak_memory_bytes) AS `memoryBytes` " +
                     std::string(kAudit) + name +
                     " AND is_internal = 0 GROUP BY 1, 2 ORDER BY sum(query_time) DESC LIMIT 2000",
                 " calls totalMs mostMs rows rowsRead memoryBytes ")) {
            auto shape = without_values(text(s, "text"), "'\"");
            auto& k = kinds[text(s, "login") + " " + shape];
            if (k.is_null())
                k = {{"text", std::move(shape)}, {"login", text(s, "login")}};
            for (const auto* key : {"calls", "totalMs", "rows", "rowsRead"})
                k[key] = number(k, key) + number(s, key);
            for (const auto* key : {"mostMs", "memoryBytes"})
                k[key] = std::max(number(k, key), number(s, key));
            all += number(s, "totalMs");
        }
        std::vector<json> list;
        for (auto& [_, k] : kinds) {
            k["meanMs"] = number(k, "totalMs") / std::max(1.0, number(k, "calls"));
            k["sharePercent"] = all > 0 ? 100 * number(k, "totalMs") / all : 0.0;
            list.push_back(std::move(k));
        }
        std::ranges::sort(list, std::greater{}, [](const json& k) { return number(k, "totalMs"); });
        list.resize(std::min<std::size_t>(list.size(), 50));
        out["statements"] = {{"on", true}, {"list", std::move(list)}};
    } catch (const DatabaseUnavailable&) {
        out["history"] = json::array();
        out["statements"] = {{"on", false}, {"list", json::array()}};
    }
    return out;
}

void add(json& to,
         const char* level,
         const std::string& what,
         const std::string& why,
         const std::string& how,
         const std::string& statement = {}) {
    json one{{"level", level}, {"what", what}, {"why", why}, {"how", how}};
    if (!statement.empty())
        one["statement"] = statement;
    to.push_back(std::move(one));
}

std::string size(double bytes) {
    constexpr std::array kUnits{"B", "kB", "MB", "GB", "TB"};
    std::size_t unit = 0;
    for (; bytes >= 1024 && unit + 1 < kUnits.size(); ++unit)
        bytes /= 1024;
    return fmt::format("{:.{}f} {}", bytes, unit == 0 || bytes >= 100 ? 0 : 1, kUnits.at(unit));
}

const json& list_of(const json& facts, const char* key) {
    static const json kNone = json::array();
    const auto it = facts.find(key);
    return it != facts.end() && it->is_array() ? *it : kNone;
}

std::string word(const json& of, const char* key) {
    const auto it = of.find(key);
    return it != of.end() && it->is_string() ? it->get<std::string>() : std::string();
}

void slow_statements(const json& facts, json& out) {
    const auto it = facts.find("statements");
    if (it == facts.end())
        return;
    if (!it->value("on", false)) {
        if (word(facts, "kind") == "PostgreSQL")
            add(out,
                "low",
                "The server does not count its statements",
                "Without it nobody sees which statement takes the time.",
                "Add pg_stat_statements to shared_preload_libraries of the server and restart it. "
                "The console's database has the extension already.");
        return;
    }
    for (const auto& s : it->at("list")) {
        if (number(s, "calls") >= 20 && number(s, "meanMs") >= 100)
            add(out,
                number(s, "sharePercent") >= 30 ? "high" : "medium",
                fmt::format("A statement takes {:.0f} ms on average", number(s, "meanMs")),
                fmt::format("It ran {:.0f} times and is {:.0f} percent of all the time. {}",
                            number(s, "calls"),
                            number(s, "sharePercent"),
                            word(s, "text").substr(0, 200)),
                "Look whether it reads more rows than it returns, and whether an index fits its "
                "conditions.");
    }
}

void postgres_improvements(const json& facts, json& out) {
    const auto& now = facts.contains("now") ? facts.at("now") : json::object();
    const auto& counted = facts.contains("counters") ? facts.at("counters") : json::object();
    const auto& server = facts.contains("server") ? facts.at("server") : json::object();
    const auto settings = server.value("settings", json::object());
    const auto setting = [&](const char* name) { return settings.value(name, std::string("-")); };

    const auto most = number(now, "connectionsMost");
    if (most > 0 && number(now, "connections") >= 0.8 * most)
        add(out,
            "high",
            fmt::format(
                "{:.0f} of {:.0f} connections are in use", number(now, "connections"), most),
            "When all are in use, the next function that wants one is refused.",
            "Lower the setting for the connections to the database at the functions with the most "
            "sessions, or raise max_connections.");
    if (number(server, "oldestRowAge") > 1e9)
        add(out,
            "high",
            "Old rows have not been cleaned for very long",
            fmt::format("{:.1f} of 2.1 thousand million transactions are used. At the end the "
                        "server takes no writes.",
                        number(server, "oldestRowAge") / 1e9),
            "Look for a transaction that never ends, then clean the whole database.",
            "VACUUM (FREEZE, ANALYZE);");
    if (number(now, "longestTransactionSeconds") > 900)
        add(out,
            "high",
            fmt::format("A transaction is open for {:.0f} minutes",
                        number(now, "longestTransactionSeconds") / 60),
            "As long as it is open, deleted rows cannot be cleaned up, and its locks stay.",
            "Find it under Sessions. Restart that function if it does not end.");
    if (number(server, "behindMs") > 10'000)
        add(out,
            "high",
            fmt::format("A standby is {:.0f} seconds behind", number(server, "behindMs") / 1000),
            "If the leading server fails now, it takes longer until the standby takes over.",
            "Look at the disk and the network of the standby.");
    if (server.value("leads", false) && number(server, "standbys") == 0)
        add(out,
            "medium",
            "No other server copies this one",
            "If it fails, the functions that use it stop until it is back.",
            "Run a second server as a standby. See the guide on failover.");
    const auto blocks = number(counted, "blocksFromMemory") + number(counted, "blocksFromDisk");
    if (blocks > 100'000 && number(counted, "blocksFromMemory") < 0.95 * blocks)
        add(out,
            "medium",
            fmt::format("Only {:.0f} percent is read from memory",
                        100 * number(counted, "blocksFromMemory") / blocks),
            "Reading from disk is many times slower. 99 percent is usual for this kind of use.",
            fmt::format("Give the server more memory: shared_buffers is {}. A quarter of the "
                        "computer's memory is a usual value.",
                        setting("shared_buffers")));
    const auto background = server.value("background", json::object());
    const auto asked = number(background, "checkpoints_req");
    if (asked > 10 && asked > 0.5 * number(background, "checkpoints_timed"))
        add(out,
            "medium",
            "The server has to write out its memory too often",
            fmt::format("{:.0f} of {:.0f} times because the log was full, and not by the clock.",
                        asked,
                        asked + number(background, "checkpoints_timed")),
            fmt::format("Raise max_wal_size. It is {}.", setting("max_wal_size")));
    if (number(counted, "temporaryBytes") > 1024.0 * 1024 * 1024)
        add(out,
            "low",
            size(number(counted, "temporaryBytes")) + " went through temporary files",
            "Sorting did not fit into the memory of a session.",
            fmt::format("Find the statements with temporary files, or raise work_mem. It is {}.",
                        setting("work_mem")));
    if (number(counted, "deadlocks") > 0)
        add(out,
            "low",
            fmt::format("{:.0f} deadlocks", number(counted, "deadlocks")),
            "Two transactions waited for each other, and the server stopped one of them.",
            "The log of the server names both statements. They should take their rows in the same "
            "order.");
    if (setting("autovacuum") == "off")
        add(out,
            "high",
            "The server does not clean up by itself",
            "Deleted rows stay, tables grow and get slower.",
            "Switch autovacuum on.");
    for (const auto& s : list_of(server, "waitForRestart"))
        add(out,
            "low",
            "The setting " + s.get<std::string>() + " waits for a restart",
            "It was changed, but the server still works with the old value.",
            "Restart the database server at a quiet time.");

    for (const auto& t : list_of(facts, "tables")) {
        const auto name = word(t, "name");
        const auto rows = number(t, "rows");
        const auto dead = number(t, "deadRows");
        if (dead > 10'000 && dead > 0.2 * (rows + dead))
            add(out,
                "medium",
                "Table " + name + " has many dead rows",
                fmt::format("{:.0f} of {:.0f} percent: they take space and every full read passes "
                            "them.",
                            100 * dead / (rows + dead),
                            100.0),
                "Clean it up at a quiet time.",
                "VACUUM (ANALYZE) " + name + ";");
        const auto reads = number(t, "fullReads");
        if (reads > 50 && number(t, "rowsReadInFull") / reads > 50'000)
            add(out,
                "medium",
                "Table " + name + " is often read from one end to the other",
                fmt::format("{:.0f} times, {:.0f} rows each time.",
                            reads,
                            number(t, "rowsReadInFull") / reads),
                "Find the statement under Statements. An index on the columns of its condition "
                "usually helps.");
        if (rows > 10'000 && t.contains("analyzed") && t.at("analyzed").is_null())
            add(out,
                "low",
                "Table " + name + " was never analysed",
                "The server guesses how many rows a condition gives, and may choose a slow way.",
                "Let it count.",
                "ANALYZE " + name + ";");
    }
    const auto indexes = facts.value("indexes", json::object());
    for (const auto& i : list_of(indexes, "broken"))
        add(out,
            "high",
            "Index " + i.get<std::string>() + " is not complete",
            "Every write maintains it, and no read uses it.",
            "Build it again.",
            "REINDEX INDEX CONCURRENTLY " + i.get<std::string>() + ";");
    for (const auto& i : list_of(indexes, "double"))
        add(out,
            "medium",
            "Index " + word(i, "name") + " is there twice",
            word(i, "same") + " is the same. The second one takes " + size(number(i, "bytes")) +
                " and slows each write.",
            "Remove one of them in the next version of the schema.",
            "DROP INDEX CONCURRENTLY " + word(i, "name") + ";");
    for (const auto& i : list_of(indexes, "missing"))
        add(out,
            "medium",
            "Table " + word(i, "table") + " has no index for its rule " + word(i, "rule"),
            "Each delete or change in the other table reads this one from one end to the other.",
            "Add one in the next version of the schema.",
            "CREATE INDEX CONCURRENTLY ON " + word(i, "table") + " (" + word(i, "columns") + ");");
    for (const auto& i : list_of(indexes, "unused"))
        if (number(i, "bytes") >= 10.0 * 1024 * 1024)
            add(out,
                "low",
                "Index " + word(i, "name") + " was never used",
                "It takes " + size(number(i, "bytes")) +
                    " and slows each write. That counts since the figures of this server began, "
                    "and "
                    "a standby counts for itself.",
                "Watch it over a month with its bills and reports before you remove it.");
}

void doris_improvements(const json& facts, json& out) {
    int stores = 0;
    for (const auto& s : list_of(facts, "servers")) {
        const auto name = word(s, "name");
        if (!s.value("alive", true))
            add(out,
                "high",
                "Server " + name + " does not answer",
                "It " + word(s, "role") + ".",
                "Look at its log and start it again.");
        if (!s.contains("diskPercent"))
            continue;
        ++stores;
        if (const auto disk = number(s, "diskPercent"); disk >= 75)
            add(out,
                disk >= 85 ? "high" : "low",
                fmt::format("The disk of {} is {:.0f} percent full", name, disk),
                "Near the limit of the server it takes no more records. They then wait at the CHF.",
                "Shorten how long records are kept, or add a disk.");
    }
    if (stores == 1)
        add(out,
            "medium",
            "All data is on one server",
            "If it is lost, the records are lost that are in no backup.",
            "Run three storing servers with three copies of each table.");
    for (const auto& t : list_of(facts, "tables")) {
        const auto pieces = number(t, "pieces");
        if (pieces > 1000 && number(t, "bytes") / pieces < 10.0 * 1024 * 1024)
            add(out,
                "medium",
                "Table " + word(t, "name") + " is cut into very small pieces",
                fmt::format(
                    "{:.0f} pieces with {} each, in {:.0f} partitions. Every one costs memory "
                    "and is opened by a read of its day.",
                    pieces,
                    size(number(t, "bytes") / pieces),
                    number(t, "partitions")),
                "Use fewer buckets for new partitions. 1 to 10 GB for a piece is usual. With "
                "little "
                "data, as in a test, it does no harm.");
        if (const auto versions = number(t, "versionsMost"); versions >= 100)
            add(out,
                versions >= 500 ? "high" : "medium",
                fmt::format(
                    "Table {} has {:.0f} versions that are not merged", word(t, "name"), versions),
                "Each load makes one. Reads get slower, and near 2,000 the server refuses loads.",
                "Load larger groups of records less often, or give the merging more threads.");
    }
    double statements = 0, failed = 0;
    for (const auto& m : list_of(facts, "history")) {
        statements += number(m, "statements");
        failed += number(m, "failed");
    }
    if (failed > 0)
        add(out,
            failed > 0.01 * statements ? "high" : "low",
            fmt::format("{:.0f} statements failed in the last hour", failed),
            fmt::format("Of {:.0f}.", statements),
            "The audit log of Doris has the message of each.");
}

void kafka_improvements(const json& facts, json& out) {
    const auto brokers = list_of(facts, "brokers").size();
    for (const auto& t : list_of(facts, "topics")) {
        const auto name = word(t, "name");
        const auto parts = number(t, "partitions");
        if (const auto n = number(t, "withoutLeader"); n > 0)
            add(out,
                "high",
                fmt::format("Topic {}: {:.0f} partitions have no leader", name, n),
                "Nobody can write to them or read from them.",
                "Start the broker that is missing.");
        else if (const auto few = number(t, "copiesMissing"); few > 0)
            add(out,
                "high",
                fmt::format("Topic {}: {:.0f} of {:.0f} partitions miss a copy", name, few, parts),
                "If one more broker fails, messages can be lost.",
                "Look whether a broker is down or too slow to follow.");
        if (number(t, "copies") == 1)
            add(out,
                "medium",
                "Topic " + name + " has one copy only",
                "When its broker is lost, its messages are lost.",
                brokers >= 3 ? "Give it three copies."
                             : "Run three brokers, and give it three copies.");
        else if (number(t, "copies") >= 3 &&
                 word(t.value("settings", json::object()), "min.insync.replicas") == "1")
            add(out,
                "low",
                "Topic " + name + " confirms a message with one copy",
                "It has more copies, but a writer does not wait for them.",
                "Set min.insync.replicas to 2.");
        if (const auto lead = number(t, "leadsMostPercent");
            brokers >= 3 && parts >= 6 && lead > 60)
            add(out,
                "low",
                fmt::format("Topic {}: one broker does {:.0f} percent of the work", name, lead),
                "The others have little to do.",
                "Spread the leaders again.",
                "kafka-leader-election.sh --election-type PREFERRED --topic " + name);
    }
    for (const auto& g : list_of(facts, "groups")) {
        const auto name = word(g, "name");
        const auto behind = number(g, "behind");
        const auto readers = number(g, "readers");
        if (behind > 0 && readers == 0)
            add(out,
                behind > 10'000 ? "high" : "medium",
                fmt::format("Group {} has {:.0f} messages waiting and no reader", name, behind),
                "Nobody takes them, and they are deleted after the time that the topic keeps them.",
                "Start the function that reads for this group.");
        else if (behind > 10'000)
            add(out,
                "medium",
                fmt::format("Group {} is {:.0f} messages behind", name, behind),
                "If it goes on growing, the readers are slower than the writers.",
                "Watch the chart. Run more instances of the reading function, at most one for each "
                "partition.");
        if (const auto parts = number(g, "partitions"); parts > 0 && readers > parts)
            add(out,
                "low",
                fmt::format(
                    "Group {} has {:.0f} readers for {:.0f} partitions", name, readers, parts),
                "A partition has one reader at a time, so some have nothing to do.",
                "Run fewer instances or add partitions.");
    }
}

} // namespace

std::string without_values(std::string_view statement, std::string_view quotes) {
    std::string out;
    const auto is_word = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$' || c == '.';
    };
    const auto space = [&] {
        if (!out.empty() && out.back() != ' ')
            out += ' ';
    };
    const auto value = [&] { // one "?" for a list of them
        const auto last = out.find_last_not_of(", ");
        if (last != std::string::npos && out[last] == '?' &&
            out.find(',', last) != std::string::npos)
            out.resize(last + 1);
        else
            out += '?';
    };
    for (std::size_t i = 0; i < statement.size(); ++i) {
        const char c = statement[i];
        if (quotes.find(c) != std::string_view::npos) {
            for (++i; i < statement.size(); ++i) {
                if (statement[i] == '\\')
                    ++i;
                else if (statement[i] == c && i + 1 < statement.size() && statement[i + 1] == c)
                    ++i;
                else if (statement[i] == c)
                    break;
            }
            value();
        } else if (c == '-' && statement.substr(i, 2) == "--") {
            i = std::min(statement.find('\n', i), statement.size());
            space();
        } else if (c == '/' && statement.substr(i, 2) == "/*") {
            const auto end = statement.find("*/", i + 2);
            i = end == std::string_view::npos ? statement.size() : end + 1;
            space();
        } else if (c == '$' && (out.empty() || !is_word(out.back()))) {
            // $1 is a place for a value; $tag$ ... $tag$ is a text.
            auto end = i + 1;
            while (end < statement.size() && statement[end] != '$' && is_word(statement[end]))
                ++end;
            if (end < statement.size() && statement[end] == '$') {
                const auto tag = statement.substr(i, end - i + 1);
                const auto close = statement.find(tag, end + 1);
                i = close == std::string_view::npos ? statement.size() : close + tag.size() - 1;
                value();
            } else {
                out += statement.substr(i, end - i);
                i = end - 1;
            }
        } else if (std::isdigit(static_cast<unsigned char>(c)) != 0 &&
                   (out.empty() || !is_word(out.back()))) {
            while (i + 1 < statement.size() && is_word(statement[i + 1]))
                ++i;
            value();
        } else if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            space();
        } else {
            out += c;
        }
    }
    return out;
}

json improvements(const json& facts) {
    std::vector<json> found;
    json all = json::array();
    const auto kind = word(facts, "kind");
    if (kind == "PostgreSQL")
        postgres_improvements(facts, all);
    else if (kind == "Doris")
        doris_improvements(facts, all);
    else if (kind == "Kafka")
        kafka_improvements(facts, all);
    slow_statements(facts, all);
    for (const auto* level : {"high", "medium", "low"})
        for (const auto& one : all)
            if (one.at("level") == level)
                found.push_back(one);
    return found;
}

json database_pulse(const nf_config::Database& database,
                    const json& settings,
                    const std::string& own_url) {
    if (database.kind == "PostgreSQL")
        return Postgres(database, own_url).ask(kPulse);
    if (database.kind != "Doris")
        throw DatabaseUnavailable("Only PostgreSQL, Doris and Kafka tell their load.");
    Doris doris(database, settings);
    const auto use =
        doris.ask("SELECT coalesce(sum(MEMORY_USAGE_BYTES), 0) AS `memoryBytes`, "
                  "round(coalesce(sum(CPU_USAGE_PERCENT), 0), 1) AS `processorPercent`, "
                  "coalesce(sum(LOCAL_SCAN_BYTES_PER_SECOND), 0) AS `readBytesPerSecond` "
                  "FROM workload_group_resource_usage",
                  " memoryBytes processorPercent readBytesPerSecond ");
    const auto running =
        doris.ask("SELECT count(*) AS `active`, coalesce(max(QUERY_TIME_MS), 0) / 1000 AS "
                  "`longestStatementSeconds`, unix_timestamp() * 1000 AS `at` FROM active_queries "
                  "WHERE `SQL` NOT LIKE '%active_queries%'",
                  " active longestStatementSeconds at ");
    json now = use.empty() ? json::object() : use[0];
    if (!running.empty())
        now.update(running[0]);
    const auto at = now.value("at", std::int64_t{0});
    now.erase("at");
    const auto rows = doris.ask("SELECT coalesce(sum(TABLE_ROWS), 0) AS `rows`, "
                                "coalesce(sum(DATA_LENGTH), 0) AS `bytes` FROM tables WHERE "
                                "TABLE_SCHEMA = " +
                                    doris.quoted(database.name),
                                " rows bytes ");
    return {{"at", at},
            {"counters", {{"rowsAdded", rows[0].at("rows")}, {"bytesAdded", rows[0].at("bytes")}}},
            {"now", std::move(now)}};
}

json database_load(const nf_config::Database& database,
                   const json& settings,
                   const std::string& own_url) {
    json out;
    if (database.kind == "Doris") {
        out = doris_load(database, settings);
    } else if (database.kind == "PostgreSQL") {
        Postgres postgres(database, own_url);
        out = postgres.ask(kPulse);
        out["kind"] = database.kind;
        out["server"] = postgres.ask(kFacts);
        out["waits"] = out["server"]["waits"];
        out["blocked"] = out["server"]["blocked"];
        out["tables"] = postgres.ask(kTables);
        out["indexes"] = postgres.ask(kIndexes);
        out["statements"] = statements_of(database, own_url);
    } else {
        throw DatabaseUnavailable("Only PostgreSQL, Doris and Kafka tell their load.");
    }
    out["improvements"] = improvements(out);
    return out;
}

} // namespace oam_gui_bff
