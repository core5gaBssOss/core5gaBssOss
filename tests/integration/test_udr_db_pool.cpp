// ADR-0800: the UDR's stores share one bounded PostgreSQL pool (db_pool_size, env
// UDR_DB_POOL_SIZE) instead of opening one connection per store class -- 83 of them, all at
// start-up, which lengthened its start under load ("udr never became reachable" in CI). Real nrf +
// udr processes over TLS 1.3 + mTLS HTTP/2 with real NRF tokens and the real PostgreSQL the UDR
// uses. The connection count is read from pg_stat_activity: without the pool it is one per store
// class plus the expiry sweeper's; with it, the pool size plus the sweeper's.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/uuid.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <pqxx/pqxx>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

constexpr const char* kBase = "https://127.0.0.1:7781/nudr-dr/v2/";

std::string database_url() {
    const char* env = std::getenv("UDR_DATABASE_URL");
    return env != nullptr ? env : "postgresql://udr:udr@localhost:5437/udr";
}

sbi_core::http2::Client make_client() {
    sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    return sbi_core::http2::Client(std::move(tls));
}

bool wait_reachable(sbi_core::http2::Client& client, const std::string& url) {
    return nf_test::wait_until_ready(
        [&] {
            sbi_core::http2::ClientRequest req;
            req.method = "GET";
            req.url = url;
            return client.send(req).has_value();
        },
        std::chrono::milliseconds(10000));
}

// A nudr-dr token whose sub is `nf_instance_id` (registered with the NRF first).
std::string fetch_token(const std::string& nf_instance_id) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7777/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body = "grant_type=client_credentials&nfInstanceId=" + nf_instance_id +
               "&scope=nudr-dr&targetNfType=UDR";
    auto resp = nf_test::send_token_request_as(req, nf_instance_id);
    for (int attempt = 0; attempt < 50 && resp.has_value() && resp->status == 400; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100)); // the UDR's NFRegister
        resp = nf_test::send_token_request_as(req, nf_instance_id);
    }
    if (!resp.has_value() || resp->status != 200) {
        return "";
    }
    return json::parse(resp->body).at("access_token").get<std::string>();
}

// Connections to the UDR's database other than this query's own.
long udr_connections() {
    pqxx::connection conn(database_url());
    pqxx::work txn(conn);
    const auto row = txn.exec("SELECT count(*) FROM pg_stat_activity "
                              "WHERE datname = current_database() AND pid <> pg_backend_pid()")
                         .one_row();
    return row[0].as<long>();
}

bool database_reachable() {
    try {
        pqxx::connection c(database_url());
        return c.is_open();
    } catch (const std::exception&) {
        return false;
    }
}

} // namespace

TEST(UdrDbPool, StoresShareABoundedPoolAndConcurrentReadsAllAnswer) {
    if (!database_reachable()) {
        GTEST_SKIP() << "the UDR's PostgreSQL is not reachable at " << database_url();
    }
    const long before = udr_connections();

    nf_test::SpawnedProcess nrf(NRF_PATH);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    setenv("UDR_DB_POOL_SIZE", "3", 1);
    nf_test::SpawnedProcess udr(UDR_PATH);
    unsetenv("UDR_DB_POOL_SIZE");
    ASSERT_GT(udr.pid(), 0);

    auto client = make_client();
    ASSERT_TRUE(wait_reachable(client, std::string(kBase) + "subscription-data/nonexistent"))
        << "udr never became reachable";
    const auto token = fetch_token(sbi_core::generate_uuid_v4());
    ASSERT_FALSE(token.empty());

    // Reads that land on different stores; more of them at once than the pool has connections.
    const std::vector<std::string> paths{
        "subscription-data/imsi-999700000099999/context-data/amf-3gpp-access",
        "subscription-data/imsi-999700000099999/context-data/amf-non-3gpp-access",
        "policy-data/ues/imsi-999700000099999/am-data",
        "policy-data/bdt-data/bdt-pool-test-none",
    };
    constexpr int kParallel = 16;
    std::vector<int> status(kParallel, 0);
    {
        std::vector<std::jthread> workers;
        for (int i = 0; i < kParallel; ++i) {
            workers.emplace_back([&, i] {
                auto c = make_client();
                sbi_core::http2::ClientRequest req;
                req.method = "GET";
                req.url = std::string(kBase) + paths[static_cast<std::size_t>(i) % paths.size()];
                req.headers.emplace("authorization", "Bearer " + token);
                const auto resp = c.send(req);
                status[static_cast<std::size_t>(i)] = resp.has_value() ? resp->status : -1;
            });
        }
    }
    for (int i = 0; i < kParallel; ++i) {
        EXPECT_TRUE(status[static_cast<std::size_t>(i)] == 200 ||
                    status[static_cast<std::size_t>(i)] == 404)
            << "request " << i << " answered " << status[static_cast<std::size_t>(i)];
    }

    // The pool's 3 plus the expiry sweeper's own connection; without the pool this is one per
    // store class (83) plus the sweeper's.
    const long opened = udr_connections() - before;
    EXPECT_LE(opened, 4) << "the UDR holds " << opened << " PostgreSQL connections";
    EXPECT_GE(opened, 1);
}

// ADR-0828: PostgreSQL restarts -- here it ends every connection the UDR holds, which is what its
// clients see. Before, each pooled connection stayed dead and the UDR answered 500 until it was
// restarted itself.
TEST(UdrDbPool, ReadsAnswerAfterTheServerClosedEveryConnection) {
    if (!database_reachable()) {
        GTEST_SKIP() << "the UDR's PostgreSQL is not reachable at " << database_url();
    }
    nf_test::SpawnedProcess nrf(NRF_PATH);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    setenv("UDR_DB_POOL_SIZE", "3", 1);
    nf_test::SpawnedProcess udr(UDR_PATH);
    unsetenv("UDR_DB_POOL_SIZE");
    ASSERT_GT(udr.pid(), 0);
    auto client = make_client();
    ASSERT_TRUE(wait_reachable(client, std::string(kBase) + "subscription-data/nonexistent"));
    const auto token = fetch_token(sbi_core::generate_uuid_v4());
    ASSERT_FALSE(token.empty());
    const auto read = [&] {
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = std::string(kBase) +
                  "subscription-data/imsi-999700000099999/context-data/amf-3gpp-access";
        req.headers.emplace("authorization", "Bearer " + token);
        const auto resp = client.send(req);
        return resp.has_value() ? resp->status : -1;
    };
    ASSERT_EQ(read(), 404);

    {
        pqxx::connection conn(database_url());
        pqxx::work txn(conn);
        const auto ended =
            txn.exec("SELECT count(pg_terminate_backend(pid)) FROM pg_stat_activity "
                     "WHERE datname = current_database() AND pid <> pg_backend_pid()")
                .one_row();
        ASSERT_GE(ended[0].as<long>(), 3);
        txn.commit();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    for (int i = 0; i < 6; ++i) { // more reads than the pool has connections
        EXPECT_EQ(read(), 404) << "read " << i;
    }
}
