// Redis/Valkey startup connection with the architecture-bonded fail-fast rule (see nf_config.hpp
// fatal()). sw::redis::Redis connects lazily -- constructing it never fails, so a bad URL or a down
// server is only discovered on the first command, far from startup. This forces a real connection
// with PING at startup and terminates the process on failure, so no NF ever runs without its
// in-memory store.
#pragma once

#include <chrono>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <sw/redis++/redis++.h>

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

// Construct a Redis client and prove connectivity now (PING). On any failure, log and exit --
// never return a client that is not known to be connected.
inline std::shared_ptr<sw::redis::Redis>
connect_redis_or_die(const std::string& url, std::string_view nf, const RedisAuth& auth = {}) {
    try {
        const auto opts = detail::redis_options(url, auth);
        auto redis = std::make_shared<sw::redis::Redis>(opts.connection, opts.pool);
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
