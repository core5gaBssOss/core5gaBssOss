#include "nf_config/databases.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <memory>
#include <netdb.h>
#include <poll.h>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>

namespace nf_config {

using nlohmann::json;

namespace {

constexpr std::array<std::string_view, 2> kPostgres{"postgresql://", "postgres://"};
constexpr std::string_view kValkey = "tcp://";
// Doris is named by separate settings: <prefix>host, <prefix>port, <prefix>user, <prefix>database.
constexpr std::array<const char*, 2> kDoris{"doris_", "feature_store_"};

struct Url {
    std::string scheme, user, password, host, port, name, query;
};

std::optional<Url> split(const std::string& text) {
    Url out;
    const auto start = text.find("://");
    if (start == std::string::npos) {
        return std::nullopt;
    }
    out.scheme = text.substr(0, start + 3);
    auto rest = text.substr(start + 3);
    if (const auto q = rest.find('?'); q != std::string::npos) {
        out.query = rest.substr(q);
        rest.resize(q);
    }
    if (const auto slash = rest.find('/'); slash != std::string::npos) {
        out.name = rest.substr(slash + 1);
        rest.resize(slash);
    }
    if (const auto at = rest.rfind('@'); at != std::string::npos) {
        const auto who = rest.substr(0, at);
        const auto colon = who.find(':');
        out.user = who.substr(0, colon);
        out.password = colon == std::string::npos ? "" : who.substr(colon + 1);
        rest.erase(0, at + 1);
    }
    if (rest.find(',') != std::string::npos) { // several servers, each with its port (ADR-1023)
        out.host = rest;
        return out;
    }
    const auto colon = rest.rfind(':');
    if (colon != std::string::npos && rest.find(']', colon) == std::string::npos) {
        out.port = rest.substr(colon + 1);
        rest.resize(colon);
    }
    out.host = rest;
    return out;
}

bool is_name(const std::string& text) {
    return !text.empty() && text.size() <= 253 && std::ranges::all_of(text, [](unsigned char c) {
        return std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == ':' || c == '[' ||
               c == ']' || c == ',';
    });
}

bool is_list(const std::string& host) {
    return host.find(',') != std::string::npos;
}

std::vector<std::string> servers_of(const Database& database) {
    std::vector<std::string> out;
    std::istringstream list(database.host);
    for (std::string one; std::getline(list, one, ',');) {
        out.push_back(one);
    }
    return out;
}

std::string escaped(const std::string& text) {
    constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : text) {
        if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += {'%', kHex[c >> 4], kHex[c & 15]};
        }
    }
    return out;
}

std::string text_of(const json& change, const char* key, const std::string& otherwise) {
    const auto it = change.find(key);
    if (it == change.end() || it->is_null()) {
        return otherwise;
    }
    if (!it->is_string()) {
        throw std::invalid_argument(std::string(key) + " must be a text");
    }
    return it->get<std::string>();
}

std::string doris_prefix(const std::string& setting) {
    for (const auto* prefix : kDoris) {
        if (setting == std::string(prefix) + "host") {
            return prefix;
        }
    }
    return {};
}

struct Descriptor {
    int fd = -1;
    explicit Descriptor(int value) : fd(value) {}
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    ~Descriptor() {
        if (fd >= 0) {
            ::close(fd);
        }
    }
};

bool ready(int fd, short events, std::chrono::steady_clock::time_point until) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        until - std::chrono::steady_clock::now());
    pollfd p{fd, events, 0};
    return left.count() > 0 && ::poll(&p, 1, static_cast<int>(left.count())) == 1;
}

} // namespace

std::optional<Database> database_of_url(const std::string& setting, const std::string& url) {
    const auto parts = split(url);
    if (!parts) {
        return std::nullopt;
    }
    const bool postgres = std::ranges::find(kPostgres, parts->scheme) != kPostgres.end();
    if (!postgres && parts->scheme != kValkey) {
        return std::nullopt;
    }
    int port = postgres ? 5432 : 6379;
    if (!parts->port.empty()) {
        std::from_chars(parts->port.data(), parts->port.data() + parts->port.size(), port);
    }
    return Database{postgres ? "PostgreSQL" : "Valkey",
                    setting,
                    parts->host,
                    port,
                    parts->name.empty() && !postgres ? "0" : parts->name,
                    parts->user};
}

std::vector<Database> databases_of(const json& config) {
    std::vector<Database> out;
    if (!config.is_object()) {
        return out;
    }
    for (const auto& [key, value] : config.items()) {
        if (!value.is_string()) {
            continue;
        }
        if (key.ends_with("database_url") || key.ends_with("redis_url")) {
            if (auto database = database_of_url(key, value.get<std::string>())) {
                database->user = key == "redis_url" ? config.value("redis_user", database->user)
                                                    : database->user;
                out.push_back(std::move(*database));
            }
        } else if (const auto prefix = doris_prefix(key); !prefix.empty()) {
            out.push_back({"Doris",
                           key,
                           value.get<std::string>(),
                           config.value(prefix + "port", 9030),
                           config.value(prefix + "database", ""),
                           config.value(prefix + "user", "")});
        }
    }
    return out;
}

json with_database(json config, const std::string& setting, const json& change) {
    if (!config.contains(setting) || !config.at(setting).is_string() || !change.is_object()) {
        throw std::invalid_argument("no database has its address in the setting " + setting);
    }
    const auto address = config.at(setting).get<std::string>();
    const auto prefix = doris_prefix(setting);
    const auto before = prefix.empty()
                            ? database_of_url(setting, address)
                            : std::optional<Database>{databases_of(json{{setting, address}}).at(0)};
    if (!before) {
        throw std::invalid_argument("no database has its address in the setting " + setting);
    }
    const auto host = text_of(change, "host", before->host);
    if (!is_name(host)) {
        throw std::invalid_argument("host: a name or an IP address");
    }
    const auto old_port = prefix.empty() ? before->port : config.value(prefix + "port", 9030);
    const auto port = change.value("port", json(old_port));
    if (!port.is_number_integer() || port.get<std::int64_t>() < 1 ||
        port.get<std::int64_t>() > 65535) {
        throw std::invalid_argument("port: 1 to 65535");
    }
    const auto name = text_of(
        change, "name", prefix.empty() ? before->name : config.value(prefix + "database", ""));
    if (!prefix.empty()) {
        config[setting] = host;
        config[prefix + "port"] = port;
        config[prefix + "database"] = name;
        config[prefix + "user"] = text_of(change, "user", config.value(prefix + "user", ""));
        config[prefix + "password"] =
            text_of(change, "password", config.value(prefix + "password", ""));
        return config;
    }
    auto parts = *split(address);
    const auto place = is_list(host) ? host : host + ":" + std::to_string(port.get<int>());
    if (before->kind == "Valkey") {
        if (name.empty() || name.size() > 3 ||
            !std::ranges::all_of(name, [](unsigned char c) { return std::isdigit(c) != 0; })) {
            throw std::invalid_argument("name: the number of the Valkey database");
        }
        const auto who = parts.user.empty() && parts.password.empty()
                             ? std::string{}
                             : parts.user + ":" + parts.password + "@";
        config[setting] =
            parts.scheme + who + place + (name == "0" ? "" : "/" + name) + parts.query;
        return config;
    }
    if (!is_name(name)) {
        throw std::invalid_argument("name: letters, digits, '-', '_' and '.'");
    }
    if (change.contains("user") && change.at("user").is_string()) {
        parts.user = escaped(change.at("user").get<std::string>());
    }
    if (change.contains("password") && change.at("password").is_string()) {
        parts.password = escaped(change.at("password").get<std::string>());
    }
    config[setting] = parts.scheme + parts.user +
                      (parts.password.empty() ? "" : ":" + parts.password) +
                      (parts.user.empty() ? "" : "@") + place + "/" + name + parts.query;
    return config;
}

std::optional<double> ask_database(const Database& database, std::chrono::milliseconds limit) {
    if (is_list(database.host)) { // one that answers is enough: the others take over
        const auto servers = servers_of(database);
        for (const auto& server : servers) {
            auto one = database_of_url(database.setting, "tcp://" + server).value_or(database);
            one.kind = database.kind;
            if (server.find(':') == std::string::npos) {
                one.port = database.port;
            }
            if (auto took = ask_database(one, limit / static_cast<int>(servers.size()))) {
                return took;
            }
        }
        return std::nullopt;
    }
    const auto began = std::chrono::steady_clock::now();
    const auto until = began + limit;
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    auto host = database.host;
    if (host.starts_with('[') && host.ends_with(']')) {
        host = host.substr(1, host.size() - 2);
    }
    if (::getaddrinfo(host.c_str(), std::to_string(database.port).c_str(), &hints, &found) != 0) {
        return std::nullopt;
    }
    const std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> addresses(found, ::freeaddrinfo);
    for (const auto* a = found; a != nullptr; a = a->ai_next) {
        const Descriptor socket(
            ::socket(a->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol));
        if (socket.fd < 0) {
            continue;
        }
        (void)::connect(socket.fd, a->ai_addr, a->ai_addrlen);
        int error = 0;
        socklen_t size = sizeof(error);
        if (!ready(socket.fd, POLLOUT, until) ||
            ::getsockopt(socket.fd, SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error != 0) {
            continue;
        }
        using namespace std::string_view_literals;
        // SSLRequest of the PostgreSQL protocol: its length 8 and the code 80877103.
        const auto question = database.kind == "PostgreSQL" ? "\0\0\0\x08\x04\xd2\x16\x2f"sv
                              : database.kind == "Valkey"   ? "PING\r\n"sv
                                                            : ""sv;
        if (!question.empty() &&
            ::send(socket.fd, question.data(), question.size(), MSG_NOSIGNAL) !=
                static_cast<ssize_t>(question.size())) {
            continue;
        }
        std::array<char, 64> answer{};
        if (!ready(socket.fd, POLLIN, until)) {
            continue;
        }
        const auto got = ::recv(socket.fd, answer.data(), answer.size(), 0);
        const bool right =
            database.kind == "PostgreSQL" ? got >= 1 && (answer[0] == 'S' || answer[0] == 'N')
            : database.kind == "Valkey"   ? got >= 1 && (answer[0] == '+' || answer[0] == '-')
                                          : got >= 5 && answer[4] == 0x0a; // protocol version 10
        if (right) {
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                             began)
                .count();
        }
    }
    return std::nullopt;
}

} // namespace nf_config
