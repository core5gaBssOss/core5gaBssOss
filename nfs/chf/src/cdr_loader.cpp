#include "cdr_loader.hpp"

#include "sbi_core/logging.hpp"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <ctime>
#include <set>
#include <stdexcept>
#include <utility>

#include "cdr.hpp"
#include "cdr_asn1.hpp"

namespace chf {

const char* const kCdrColumns =
    "recorded_date, charging_data_ref, invocation_sequence_number, service_type, operation, "
    "subscriber_identifier, nf_consumer_node_functionality, rating_group, granted_total_volume, "
    "granted_service_specific_units, used_total_volume, reserved_cost, reserved_cost_currency, "
    "invocation_time_stamp, serving_plmn, is_roaming, charging_information_type, "
    "service_charging_information, asn1_cdr";

namespace {

// Every row begins with its day, so that it is found without parsing the row.
constexpr std::string_view kRowStart = R"({"recorded_date":")";

std::string hex_encode(const std::vector<std::uint8_t>& bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const auto b : bytes) {
        out.push_back(kDigits[b >> 4U]);
        out.push_back(kDigits[b & 0x0FU]);
    }
    return out;
}

template <typename T> nlohmann::ordered_json or_null(const std::optional<T>& value) {
    return value.has_value() ? nlohmann::ordered_json(*value) : nlohmann::ordered_json();
}

std::size_t append_body(char* data, std::size_t size, std::size_t count, void* out) {
    static_cast<std::string*>(out)->append(data, size * count);
    return size * count;
}

} // namespace

std::string cdr_row(const CdrRecord& record) {
    // ADR-0311: UTC, not local time: TS 32.291's invocationTimeStamp is an absolute time, the
    // column has no offset, and CHFs in different time zones write into one table.
    std::tm tm{};
    gmtime_r(&record.invocation_time_stamp, &tm);
    char day[16];
    char instant[32];
    // ADR-0348: the partition is that of the record's own time, not of the time of writing.
    std::strftime(day, sizeof(day), "%Y-%m-%d", &tm);
    std::strftime(instant, sizeof(instant), "%Y-%m-%d %H:%M:%S", &tm);
    const nlohmann::ordered_json row{
        {"recorded_date", day},
        {"charging_data_ref", record.charging_data_ref},
        {"invocation_sequence_number", record.invocation_sequence_number},
        {"service_type", record.service_type},
        {"operation", record.operation},
        {"subscriber_identifier", record.subscriber_identifier},
        {"nf_consumer_node_functionality", record.nf_consumer_node_functionality},
        {"rating_group", or_null(record.rating_group)},
        {"granted_total_volume", or_null(record.granted_total_volume)},
        {"granted_service_specific_units", or_null(record.granted_service_specific_units)},
        {"used_total_volume", or_null(record.used_total_volume)},
        {"reserved_cost", or_null(record.reserved_cost)},
        {"reserved_cost_currency", or_null(record.reserved_cost_currency)},
        {"invocation_time_stamp", instant},
        {"serving_plmn", record.serving_plmn},
        {"is_roaming", record.is_roaming},
        {"charging_information_type", record.charging_information_type},
        {"service_charging_information", record.service_charging_information},
        // ADR-0089: TS 32.298 ChargingRecord in BER, as hex: Doris has no BLOB (ADR-0192).
        {"asn1_cdr", hex_encode(encode_chf_cdr(record, record.recording_network_function_id))}};
    return row.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
}

bool is_json_row(std::string_view row) {
    return row.starts_with(kRowStart);
}

// ADR-0672: a pure function, not mysql_real_escape_string. That call reads connection state that a
// query on another thread updates.
std::string sql_escape(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (const char c : value) {
        switch (c) {
            case '\0':
                out += "\\0";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\x1a':
                out += "\\Z";
                break;
            case '\\':
            case '\'':
            case '"':
                out += '\\';
                out += c;
                break;
            default:
                out += c;
        }
    }
    return out;
}

std::string cdr_tuple(const std::string& row) {
    if (!is_json_row(row)) {
        return row;
    }
    std::string out = "(";
    const auto fields = nlohmann::ordered_json::parse(row);
    for (const auto& value : fields) {
        if (out.size() > 1) {
            out += ", ";
        }
        out += value.is_null()     ? "NULL"
               : value.is_string() ? "'" + sql_escape(value.get_ref<const std::string&>()) + "'"
                                   : value.dump();
    }
    return out + ")";
}

struct CdrLoader::Connection {
    CURL* curl = curl_easy_init();
    Connection() = default;
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    ~Connection() { curl_easy_cleanup(curl); }
};

CdrLoader::CdrLoader(std::vector<std::string> urls,
                     std::string database,
                     std::string user,
                     std::string password)
    : urls_(std::move(urls)), login_(std::move(user) + ":" + std::move(password)) {
    if (urls_.empty()) {
        throw std::invalid_argument("CdrLoader needs a URL");
    }
    for (auto& url : urls_) {
        while (url.ends_with('/')) {
            url.pop_back();
        }
        url += "/api/" + database + "/cdr/_stream_load";
    }
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

CdrLoader::~CdrLoader() = default;

std::unique_ptr<CdrLoader::Connection> CdrLoader::take() {
    {
        const std::lock_guard lock(mutex_);
        if (!idle_.empty()) {
            auto connection = std::move(idle_.back());
            idle_.pop_back();
            return connection;
        }
    }
    return std::make_unique<Connection>();
}

void CdrLoader::give_back(std::unique_ptr<Connection> connection) {
    const std::lock_guard lock(mutex_);
    idle_.push_back(std::move(connection));
}

CdrLoader::Result CdrLoader::load(const std::vector<std::string_view>& rows) {
    std::string body;
    std::set<std::string> days;
    for (const auto row : rows) {
        body += row;
        body += '\n';
        std::string day = "p";
        for (const char c : row.substr(kRowStart.size(), 10)) {
            if (c != '-') {
                day += c;
            }
        }
        days.insert(std::move(day));
    }
    std::string partitions = "partitions: ";
    for (const auto& day : days) {
        partitions += (day == *days.begin() ? "" : ",") + day;
    }

    auto connection = take();
    auto* curl = connection->curl;
    curl_slist* headers = nullptr;
    for (const auto& header : {std::string("Expect: 100-continue"), // Doris asks for it
                               std::string("format: json"),
                               std::string("read_json_by_line: true"),
                               std::string("strict_mode: true"),
                               "columns: " + std::string(kCdrColumns),
                               partitions}) {
        headers = curl_slist_append(headers, header.c_str());
    }
    std::size_t first = 0;
    {
        const std::lock_guard lock(mutex_);
        first = next_++;
    }
    auto result = Result::NoAnswer;
    // Doris may answer before it has read all rows; what is left on the connection would then be
    // taken for the next request.
    bool usable = true;
    for (std::size_t i = 0; i < urls_.size() && result == Result::NoAnswer; ++i) {
        const auto& url = urls_[(first + i) % urls_.size()];
        std::string answer;
        curl_easy_reset(curl); // keeps the connection
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
        curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
        curl_easy_setopt(curl, CURLOPT_USERPWD, login_.c_str());
        curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, usable ? 0L : 1L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append_body);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &answer);
        if (const auto code = curl_easy_perform(curl); code != CURLE_OK) {
            spdlog::warn("chf: Doris backend {}: {}", url, curl_easy_strerror(code));
            usable = false;
            continue;
        }
        const auto json = nlohmann::json::parse(answer, nullptr, false);
        if (!json.is_object() || !json.contains("Status")) { // says nothing about the rows
            spdlog::warn("chf: Doris backend {}: {}", url, answer.substr(0, 300));
            usable = false;
            continue;
        }
        const auto status = json.value("Status", "");
        const auto message = json.value("Message", "");
        if (status == "Success") {
            result = json.value("NumberLoadedRows", std::size_t{0}) == rows.size() ? Result::Stored
                                                                                   : Result::BadRow;
        } else if (json.value("NumberFilteredRows", 0) > 0 ||
                   message.find("Unknown partition") != std::string::npos) {
            result = Result::BadRow;
        } else {
            result = Result::Refused; // also "Publish Timeout": not to be read yet, so sent again
        }
        if (result != Result::Stored) {
            usable = false;
            spdlog::warn("chf: Doris backend {} did not load {} CDR(s): {} {}",
                         url,
                         rows.size(),
                         status,
                         message);
        }
    }
    curl_slist_free_all(headers);
    if (usable) {
        give_back(std::move(connection));
    }
    return result;
}

} // namespace chf
