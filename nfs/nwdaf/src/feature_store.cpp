#include "feature_store.hpp"

#include <spdlog/spdlog.h>

#include <errmsg.h>
#include <mysql.h>
#include <stdexcept>
#include <string_view>
#include <sys/socket.h>

#include "feature_sql.hpp"

namespace nwdaf {

FeatureStore::FeatureStore(const FeatureStoreOptions& o) : options_(o), max_rows_(o.max_rows) {
    connect();
}

void FeatureStore::connect() {
    const auto& o = options_;
    conn_ = mysql_init(nullptr);
    if (conn_ == nullptr) {
        throw std::runtime_error("mysql_init failed");
    }
    // libmariadb 3.4 requires TLS by default and Doris' MySQL port does not offer it, so the
    // handshake fails with "SSL is required, but the server does not support it" unless BOTH
    // options are cleared -- verify-server-cert alone forces use_ssl during auth. Same finding
    // and same two calls as CHF's CdrWriter (nfs/chf/src/cdr.cpp), reached independently here
    // when the first smoke test refused to connect. Lab-only plaintext; a deployment fronting
    // Doris with TLS turns these back on.
    my_bool ssl_enforce = 0;
    mysql_options(conn_, MYSQL_OPT_SSL_ENFORCE, &ssl_enforce);
    my_bool ssl_verify = 0;
    mysql_options(conn_, MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &ssl_verify);
    const unsigned int timeout_s = 5;
    mysql_options(conn_, MYSQL_OPT_CONNECT_TIMEOUT, &timeout_s);
    if (mysql_real_connect(conn_,
                           o.host.c_str(),
                           o.user.c_str(),
                           o.password.c_str(),
                           o.database.c_str(),
                           o.port,
                           nullptr,
                           0) == nullptr) {
        // Degrade, as CHF's writer does: NWDAF still serves NF_LOAD from the NRF, and says so.
        spdlog::warn(
            "nwdaf: feature store unreachable ({}), ABNORMAL_BEHAVIOUR analytics disabled: {}",
            o.host,
            mysql_error(conn_));
        mysql_close(conn_);
        conn_ = nullptr;
        return;
    }
    {
        const std::lock_guard lock(socket_mutex_);
        socket_ = static_cast<int>(mysql_get_socket(conn_));
        if (interrupted_) { // meanwhile
            ::shutdown(socket_, SHUT_RDWR);
        }
    }
    spdlog::info("nwdaf: connected to the feature store at {}:{}/{}", o.host, o.port, o.database);
}

void FeatureStore::interrupt() {
    const std::lock_guard lock(socket_mutex_);
    interrupted_ = true;
    if (socket_ >= 0) {
        // The waiting read ends with an error. The database ends the query when its client is gone.
        ::shutdown(socket_, SHUT_RDWR);
    }
}

void FeatureStore::close() {
    if (conn_ == nullptr) {
        return;
    }
    const std::lock_guard lock(socket_mutex_);
    socket_ = -1;
    mysql_close(conn_);
    conn_ = nullptr;
}

bool FeatureStore::connected() {
    if (interrupted_) {
        return false;
    }
    if (conn_ == nullptr) {
        connect();
    }
    return conn_ != nullptr;
}

void FeatureStore::close_if_lost() {
    // The client library's own errors are about the connection; the database's are not.
    if (const auto code = mysql_errno(conn_); code >= CR_MIN_ERROR && code <= CR_MAX_ERROR) {
        close();
    }
}

bool FeatureStore::query(const std::string& sql) {
    const auto run = [&] {
        return mysql_real_query(conn_, sql.c_str(), static_cast<unsigned long>(sql.size())) == 0;
    };
    if (run()) {
        return true;
    }
    if (interrupted_) {
        return false; // this process stops
    }
    const std::string_view reason = mysql_error(conn_);
    // Doris has one MySQL error number for everything; its own code is in the text.
    short_of_memory_ =
        reason.contains("[MEM_LIMIT_EXCEEDED]") || reason.contains("[MEM_ALLOC_FAILED]");
    spdlog::warn("nwdaf: feature store query failed: {}", reason);
    close_if_lost();
    return conn_ == nullptr && connected() && run();
}

FeatureStore::~FeatureStore() {
    close();
}

namespace {
std::string escape_date(MYSQL* c, const std::string& d) {
    std::string out(d.size() * 2 + 1, '\0');
    const auto n =
        mysql_real_escape_string(c, out.data(), d.c_str(), static_cast<unsigned long>(d.size()));
    out.resize(n);
    return out;
}
double num(const char* v) {
    return v ? std::strtod(v, nullptr) : 0.0;
}
std::int64_t integer(const char* v) {
    return v ? std::strtoll(v, nullptr, 10) : 0;
}
} // namespace

std::expected<std::vector<FeatureRow>, std::string>
FeatureStore::read_day(const std::string& date) {
    std::vector<FeatureRow> rows;
    if (!connected()) {
        return std::unexpected("feature store unreachable");
    }
    const std::string sql =
        "SELECT feature_date, subscriber_identifier, session_count, total_used_octets, "
        "max_session_octets, avg_session_octets, stddev_session_octets, roaming_cdrs "
        "FROM subscriber_features WHERE feature_date = '" +
        escape_date(conn_, date) + "'" +
        (max_rows_ > 0 ? " LIMIT " + std::to_string(max_rows_) : "");
    if (!query(sql)) {
        return std::unexpected("feature store query failed");
    }
    MYSQL_RES* res = mysql_store_result(conn_);
    if (res == nullptr) {
        return std::unexpected(std::string("feature store result failed: ") + mysql_error(conn_));
    }
    while (MYSQL_ROW r = mysql_fetch_row(res)) {
        FeatureRow row;
        row.feature_date = r[0] ? r[0] : "";
        row.subscriber_identifier = r[1] ? r[1] : "";
        row.session_count = integer(r[2]);
        row.total_used_octets = num(r[3]);
        row.max_session_octets = num(r[4]);
        row.avg_session_octets = num(r[5]);
        row.stddev_session_octets = num(r[6]);
        row.roaming_cdrs = integer(r[7]);
        rows.push_back(std::move(row));
    }
    mysql_free_result(res);
    return rows;
}

std::expected<std::string, std::string> FeatureStore::latest_date() {
    if (!connected()) {
        return std::unexpected("feature store unreachable");
    }
    const std::string sql = "SELECT MAX(feature_date) FROM subscriber_features";
    if (!query(sql)) {
        return std::unexpected("feature store query failed");
    }
    MYSQL_RES* res = mysql_store_result(conn_);
    std::string out;
    if (res != nullptr) {
        if (MYSQL_ROW r = mysql_fetch_row(res); r != nullptr && r[0] != nullptr) {
            out = r[0];
        }
        mysql_free_result(res);
    }
    return out;
}

namespace {
std::string filled(std::string sql,
                   std::initializer_list<std::pair<std::string_view, std::string>> values) {
    for (const auto& [name, value] : values) {
        for (auto at = sql.find(name); at != std::string::npos;
             at = sql.find(name, at + value.size())) {
            sql.replace(at, name.size(), value);
        }
    }
    return sql;
}

std::string time_of(std::int64_t epoch) {
    return "FROM_UNIXTIME(" + std::to_string(epoch) + ")";
}

// Of a group of windows: the first and the last one are at least so many seconds apart.
std::string span_at_least(std::int64_t seconds) {
    return "UNIX_TIMESTAMP(MAX(window_start)) - UNIX_TIMESTAMP(MIN(window_start)) >= " +
           std::to_string(seconds);
}
} // namespace

std::expected<std::int64_t, std::string> FeatureStore::read_number(const std::string& sql) {
    if (!connected()) {
        return std::unexpected("feature store unreachable");
    }
    if (!query(sql)) {
        return std::unexpected("feature store query failed");
    }
    MYSQL_RES* res = mysql_store_result(conn_);
    std::int64_t out = 0;
    if (res != nullptr) {
        if (MYSQL_ROW r = mysql_fetch_row(res); r != nullptr) {
            out = integer(r[0]);
        }
        mysql_free_result(res);
    }
    return out;
}

std::expected<std::int64_t, std::string> FeatureStore::now() {
    return read_number("SELECT UNIX_TIMESTAMP(NOW())");
}

std::expected<std::int64_t, std::string>
FeatureStore::last_usage_window(std::int64_t window_seconds) {
    return read_number("SELECT UNIX_TIMESTAMP(MAX(window_start)) FROM subscriber_usage "
                       "WHERE window_seconds = " +
                       std::to_string(window_seconds));
}

std::expected<std::int64_t, std::string>
FeatureStore::count_usage(std::int64_t from, std::int64_t window_seconds, std::int64_t min_span) {
    return read_number(
        "SELECT CAST(IFNULL(SUM(used), 0) AS BIGINT) FROM (SELECT "
        "SUM(used_octets > 0) AS used FROM subscriber_usage WHERE window_seconds = " +
        std::to_string(window_seconds) + " AND window_start >= " + time_of(from) +
        " GROUP BY subscriber_identifier, dnn HAVING " + span_at_least(min_span) + ") s");
}

std::expected<void, std::string> FeatureStore::refresh_usage(std::int64_t from,
                                                             std::int64_t window_seconds,
                                                             bool cumulative,
                                                             Part part) {
    if (!connected()) {
        return std::unexpected("feature store unreachable");
    }
    if (!query(filled(kUsageExtractSql,
                      {{":from_time", time_of(from)},
                       {":window_seconds", std::to_string(window_seconds)},
                       {":cumulative", cumulative ? "1" : "0"},
                       {":part_count", std::to_string(part.count)},
                       {":part_number", std::to_string(part.number)}}))) {
        return std::unexpected("usage could not be computed from the charging records");
    }
    return {};
}

std::expected<void, std::string> FeatureStore::refresh_days(std::int64_t from,
                                                            bool cumulative,
                                                            Part part,
                                                            const std::atomic<bool>& running) {
    const auto days = read_number("SELECT DATEDIFF(CURDATE(), DATE(" + time_of(from) + "))");
    if (!days) {
        return std::unexpected(days.error());
    }
    for (auto back = *days; back >= 0; --back) {
        if (!running) {
            return std::unexpected("stopped");
        }
        if (!query(filled(kFeatureExtractSql,
                          {{":feature_date",
                            "DATE_SUB(CURDATE(), INTERVAL " + std::to_string(back) + " DAY)"},
                           {":cumulative", cumulative ? "1" : "0"},
                           {":part_count", std::to_string(part.count)},
                           {":part_number", std::to_string(part.number)}}))) {
            return std::unexpected("the features of a day could not be computed");
        }
    }
    return {};
}

std::expected<std::vector<UsageSeries>, std::string>
FeatureStore::read_usage(const UsageQuery& wanted) {
    if (!connected()) {
        return std::unexpected("feature store unreachable");
    }
    const auto window = std::to_string(wanted.window_seconds);
    const auto sql =
        "SELECT u.subscriber_identifier, u.dnn, s.first_start, UNIX_TIMESTAMP(u.window_start), "
        "u.used_octets FROM subscriber_usage u JOIN (SELECT subscriber_identifier, dnn, "
        "UNIX_TIMESTAMP(MIN(window_start)) AS first_start FROM subscriber_usage WHERE "
        "window_seconds = " +
        window + " AND window_start >= " + time_of(wanted.history_from) +
        " GROUP BY subscriber_identifier, dnn HAVING MAX(CASE WHEN window_start >= " +
        time_of(wanted.active_from) +
        " THEN used_octets ELSE 0 END) >= " + std::to_string(std::max(1.0, wanted.min_octets)) +
        " AND " + span_at_least(wanted.min_span) +
        " ORDER BY MURMUR_HASH3_32(subscriber_identifier), subscriber_identifier, dnn LIMIT " +
        std::to_string(wanted.limit) +
        ") s ON s.subscriber_identifier = u.subscriber_identifier AND s.dnn = u.dnn WHERE "
        "u.window_seconds = " +
        window + " AND u.window_start >= " + time_of(wanted.from) + " ORDER BY 1, 2, 4";
    if (!query(sql)) {
        return std::unexpected("feature store query failed");
    }
    MYSQL_RES* res = mysql_store_result(conn_);
    if (res == nullptr) {
        return std::unexpected(std::string("feature store result failed: ") + mysql_error(conn_));
    }
    std::vector<UsageSeries> out;
    while (MYSQL_ROW r = mysql_fetch_row(res)) {
        const std::string subscriber = r[0] ? r[0] : "";
        const std::string dnn = r[1] ? r[1] : "";
        if (out.empty() || out.back().subscriber != subscriber || out.back().dnn != dnn) {
            out.push_back({subscriber, dnn, integer(r[2]), {}});
        }
        out.back().octets[integer(r[3])] = num(r[4]);
    }
    mysql_free_result(res);
    return out;
}

} // namespace nwdaf
