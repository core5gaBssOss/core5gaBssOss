// Redis/Valkey startup connection with the architecture-bonded fail-fast rule (see nf_config.hpp
// fatal()). sw::redis::Redis connects lazily -- constructing it never fails, so a bad URL or a down
// server is only discovered on the first command, far from startup. This forces a real connection
// with PING at startup and terminates the process on failure, so no NF ever runs without its
// in-memory store.
#pragma once

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sw/redis++/redis++.h>
#include <utility>
#include <vector>

#include "nf_config/nf_config.hpp"

namespace nf_config {

// ADR-0514 (REVIEW-5ae0ef1 SEC-04): the NF's own Valkey ACL user. `redis_user` and
// `redis_password_file` (environment <PREFIX>_REDIS_USER / <PREFIX>_REDIS_PASSWORD_FILE win, as
// for require<>); the password is read from a file so it is in neither a config file nor the
// environment. Neither set: the URL's own credentials, else the default user -- as before.
struct RedisAuth {
    std::string user;
    std::string password_file;
};

inline RedisAuth redis_auth(const nlohmann::json& config, const std::string& env_prefix) {
    const auto user_env = env_prefix + "_REDIS_USER";
    const auto file_env = env_prefix + "_REDIS_PASSWORD_FILE";
    return RedisAuth{
        optional<std::string>(config, "redis_user", user_env.c_str()).value_or(""),
        optional<std::string>(config, "redis_password_file", file_env.c_str()).value_or("")};
}

// ADR-0956: a pooled connection that nobody used for this long is opened again before its next
// use. Without it a connection that died in a restart of the store stays in the pool, and the
// first command on it fails, however long the store has been back.
inline constexpr std::chrono::seconds kRedisIdleLimit{10};

namespace detail {
struct RedisOptions {
    sw::redis::ConnectionOptions connection;
    sw::redis::ConnectionPoolOptions pool;
};

// `url` parsed, with `auth` applied over it. Throws (caught by the connect functions) if the
// password file cannot be read.
inline RedisOptions redis_options(const std::string& url, const RedisAuth& auth) {
    const sw::redis::Uri parsed(url);
    RedisOptions out{parsed.connection_options(), parsed.connection_pool_options()};
    auto& opts = out.connection;
    if (!auth.user.empty()) {
        opts.user = auth.user;
    }
    if (!auth.password_file.empty()) {
        std::ifstream in(auth.password_file);
        std::string password;
        if (!in || !std::getline(in, password) || password.empty()) {
            throw std::runtime_error("cannot read the Valkey password file " + auth.password_file);
        }
        opts.password = password;
    }
    if (out.pool.connection_idle_time.count() == 0) { // else from the URL
        out.pool.connection_idle_time = kRedisIdleLimit;
    }
    return out;
}
// redis++ 1.3.15 has one dynamically initialised function-local static,
// `static const std::string OK` in reply::parse(ParseTag<void>, redisReply&) (reply.cpp:150).
// Its first use initialises it. That is thread-safe in C++, but the library is built by vcpkg
// without -fsanitize=thread, so TSan cannot see the initialisation guard, while the std::string
// accesses resolve to instrumented instances in the NF binary. Two NF threads making their first
// such reply at the same time were reported as a data race (NWDAF, TSan, train 3). Parsing one
// locally built "OK" status reply here, on the thread that connects before any NF thread starts,
// initialises the static first: thread creation orders it before every later use. No command is
// sent, so nothing changes on the wire.
inline void initialise_reply_parsing() {
    static char ok[] = "OK";
    redisReply reply{};
    reply.type = REDIS_REPLY_STATUS;
    reply.str = ok;
    reply.len = 2;
    sw::redis::reply::parse<void>(reply);
}

} // namespace detail

// ADR-1023: `tcp://a:26379,b:26379,c:26379/1?sentinel=core&pool_size=8` names the watchers
// (Sentinel) of a primary and its replicas. They tell which server is the primary called "core",
// again at each new connection, so after a failure the client goes to the one that took over.
struct SentinelUrl {
    std::string primary;                            // its name at the watchers
    std::vector<std::pair<std::string, int>> nodes; // the watchers
    std::string rest;                               // the same URL with the first watcher only
};

inline std::optional<SentinelUrl> sentinel_url(const std::string& url) {
    const auto query = url.find('?');
    const auto scheme = url.find("://");
    const auto option =
        query == std::string::npos ? std::string::npos : url.find("sentinel=", query);
    if (option == std::string::npos || scheme == std::string::npos) {
        return std::nullopt;
    }
    SentinelUrl out;
    const auto end = url.find('&', option);
    const auto value = option + std::string_view("sentinel=").size();
    out.primary = url.substr(value, end == std::string::npos ? end : end - value);
    auto start = scheme + 3;
    if (const auto at = url.find('@', start); at < query) {
        start = at + 1;
    }
    const auto stop = std::min(url.find('/', start), query);
    std::istringstream list(url.substr(start, stop - start));
    std::string first;
    for (std::string node; std::getline(list, node, ',');) {
        const auto colon = node.rfind(':');
        first = first.empty() ? node : first;
        out.nodes.emplace_back(node.substr(0, colon),
                               colon == std::string::npos ? 26379
                                                          : std::stoi(node.substr(colon + 1)));
    }
    if (out.primary.empty() || out.nodes.empty()) {
        throw std::invalid_argument("sentinel: a name and at least one address are needed");
    }
    // redis++ knows neither the list nor the option: "?a&sentinel=x&b" becomes "?a&b".
    auto options = url.substr(query + 1, option - query - 1) +
                   (end == std::string::npos ? "" : url.substr(end + 1));
    if (options.ends_with('&')) {
        options.pop_back();
    }
    out.rest = url.substr(0, start) + first + url.substr(stop, query - stop) +
               (options.empty() ? "" : "?" + options);
    return out;
}

namespace detail {
// The watchers know the logins of the NFs too, with the right to ask for the primary only.
inline std::shared_ptr<sw::redis::Redis> connect_sentinel(const SentinelUrl& url,
                                                          const RedisAuth& auth) {
    auto opts = redis_options(url.rest, auth);
    if (opts.connection.connect_timeout.count() == 0) {
        opts.connection.connect_timeout = std::chrono::seconds(1);
    }
    if (opts.connection.socket_timeout.count() == 0) {
        opts.connection.socket_timeout = std::chrono::seconds(1);
    }
    sw::redis::SentinelOptions watchers;
    watchers.nodes = url.nodes;
    watchers.user = opts.connection.user;
    watchers.password = opts.connection.password;
    watchers.connect_timeout = std::chrono::milliseconds(500);
    watchers.socket_timeout = std::chrono::milliseconds(500);
    return std::make_shared<sw::redis::Redis>(std::make_shared<sw::redis::Sentinel>(watchers),
                                              url.primary,
                                              sw::redis::Role::MASTER,
                                              opts.connection,
                                              opts.pool);
}
} // namespace detail

// Construct a Redis client and prove connectivity now (PING). On any failure, log and exit --
// never return a client that is not known to be connected.
inline std::shared_ptr<sw::redis::Redis>
connect_redis_or_die(const std::string& url, std::string_view nf, const RedisAuth& auth = {}) {
    try {
        std::shared_ptr<sw::redis::Redis> redis;
        if (const auto watched = sentinel_url(url)) {
            redis = detail::connect_sentinel(*watched, auth);
        } else {
            const auto opts = detail::redis_options(url, auth);
            redis = std::make_shared<sw::redis::Redis>(opts.connection, opts.pool);
        }
        redis->ping();
        detail::initialise_reply_parsing();
        spdlog::info("{}: connected to Redis/Valkey", nf);
        return redis;
    } catch (const std::exception& e) {
        fatal(std::string(nf) + ": Redis/Valkey unavailable at startup: " + e.what());
    }
}

// Cluster-mode counterpart, for a real Valkey Cluster deployment (docs/DECISIONS.md ADR-0443).
// sw::redis::RedisCluster is a DIFFERENT client class from sw::redis::Redis: routing a command by
// its key's hash slot, following MOVED/ASK redirects, and pooling one connection set per shard are
// real behaviour of this class (sw/redis++/redis_cluster.h), not something added here. `url`'s
// "?pool_size=N" query parameter (the same convention connect_redis_or_die's own callers already
// use) sizes every shard's pool identically -- ConnectionPoolOptions::size defaults to 1 in the
// library, which would serialise a shard's whole traffic through one connection if left unset.
//
// for_each(...) forces a real connection to, and PING of, every node the seed URL's CLUSTER SLOTS
// response discovers -- the same fail-fast rule as connect_redis_or_die, but stronger: it proves
// every shard is reachable at startup, not just the one seed node.
inline std::shared_ptr<sw::redis::RedisCluster> connect_redis_cluster_or_die(
    const std::string& url, std::string_view nf, const RedisAuth& auth = {}) {
    try {
        const auto opts = detail::redis_options(url, auth);
        auto cluster = std::make_shared<sw::redis::RedisCluster>(opts.connection, opts.pool);
        cluster->for_each([](sw::redis::Redis& r) { r.ping(); });
        detail::initialise_reply_parsing();
        spdlog::info("{}: connected to Valkey Cluster (seed {})", nf, url);
        return cluster;
    } catch (const std::exception& e) {
        fatal(std::string(nf) + ": Valkey Cluster unavailable at startup: " + e.what());
    }
}

} // namespace nf_config
