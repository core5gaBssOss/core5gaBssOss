// ADR-0808 follow-up: the balance-management BINARY serves its TMF654 SBI on the sbi-core worker
// pool. ADR-0808 disclosed that no test spawned the binary, so nothing failed if its main() went
// back to a bare ioc.run(). These tests start the real process with SBI_WORKER_THREADS=4 and drive
// POST /reserveBalance over HTTP/2 + mTLS.
//
//   * ParallelReservesOnOneBucketAreAllAnsweredAndNoneIsLost: 32 reserves of 5 against a bucket
//     of 100, from 16 threads at once. Every one is answered 201; exactly 20 complete and 12 fail
//     (insufficient balance is a business outcome, ADR-0385), and the bucket ends at exactly 0
//     remaining and 100 reserved. The per-bucket conditional UPDATE serialises them; no update
//     is lost and none overdraws. This passes on one thread too: it guards correctness, not
//     concurrency.
//   * AReserveWaitingOnItsBucketDoesNotHoldUpAnotherBucket: the concurrency check. The test holds
//     bucket A's row lock (SELECT ... FOR UPDATE), sends a reserve on A, and waits until
//     PostgreSQL shows that reserve's UPDATE waiting on the lock, so one handler thread is
//     blocked inside the binary. A reserve on bucket B must then be answered within 5 s while A
//     is still waiting. On one serving thread B cannot be answered until A's lock is released,
//     so the test fails. That was checked by building main() with ioc.run() in place of
//     run_multi_threaded (ADR-0808's "Verified" update).
//
// SBI_WORKER_THREADS cannot select one thread here: sbi-core clamps it to at least 2 (ADR-0670).
//
// Needs the charging DB (TEST_BALANCE_POSTGRES_URL; the spawned binary reads
// BALANCE_MANAGEMENT_DATABASE_URL, set to the same URL unless already set); skipped when none is
// reachable. The binary takes its port (7786) from config/balance-management.json.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <optional>
#include <pqxx/pqxx>
#include <string>
#include <thread>
#include <vector>

#include "spawn_guard.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;

constexpr const char* kRoot = "https://127.0.0.1:7786/tmf-api/prepayBalanceManagement/v4";

std::string conninfo() {
    if (const char* env = std::getenv("TEST_BALANCE_POSTGRES_URL")) {
        return env;
    }
    return "postgresql://postgres@127.0.0.1:5434/charging";
}

bool reachable() {
    try {
        pqxx::connection c(conninfo());
        return c.is_open();
    } catch (const std::exception&) {
        return false;
    }
}

sbi_core::http2::Client tls_client() {
    return sbi_core::http2::Client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
}

sbi_core::http2::ClientResponse
reserve(sbi_core::http2::Client& client, const std::string& bucket, double amount) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = std::string(kRoot) + "/reserveBalance";
    req.headers.emplace("content-type", "application/json");
    req.body =
        json{{"bucket", {{"id", bucket}}}, {"amount", {{"amount", amount}, {"units", "USD"}}}}
            .dump();
    const auto resp = client.send(req);
    return resp.has_value() ? *resp : sbi_core::http2::ClientResponse{};
}

std::string status_of(const sbi_core::http2::ClientResponse& resp) {
    const auto body = json::parse(resp.body, nullptr, /*allow_exceptions=*/false);
    return body.is_object() ? body.value("status", std::string()) : std::string();
}

class BalanceManagementWorkerPool : public ::testing::Test {
protected:
    void SetUp() override {
        if (!reachable()) {
            GTEST_SKIP() << "No reachable charging DB at " << conninfo();
        }
        pqxx::connection c(conninfo());
        pqxx::work t(c);
        t.exec("DELETE FROM balance_mgmt.reserve_balance WHERE bucket_id LIKE 'test-bmwp-%'");
        t.exec("DELETE FROM balance_mgmt.bucket WHERE id LIKE 'test-bmwp-%'");
        t.commit();

        // Inherited by the child across fork()+execl(). The database URL keeps any value CI set.
        ::setenv("SBI_WORKER_THREADS", "4", 1);
        ::setenv("BALANCE_MANAGEMENT_DATABASE_URL", conninfo().c_str(), 0);
        bm_.emplace(BALANCE_MANAGEMENT_PATH);
        ASSERT_GT(bm_->pid(), 0) << "failed to fork balance-management";

        auto client = tls_client();
        const auto deadline = std::chrono::steady_clock::now() + nf_test::readiness_timeout(10s);
        long status = 0;
        while (status == 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(100ms);
            sbi_core::http2::ClientRequest probe;
            probe.method = "GET";
            probe.url = std::string(kRoot) + "/bucket/test-bmwp-probe";
            if (const auto resp = client.send(probe); resp.has_value()) {
                status = resp->status;
            }
        }
        ASSERT_NE(status, 0) << "balance-management never became reachable";
    }

    void TearDown() override {
        bm_.reset();
        ::unsetenv("SBI_WORKER_THREADS");
    }

    static void provisioned_bucket(const std::string& id, double remaining) {
        // The columns bss/provisioning writes (as BalanceLossless does).
        pqxx::connection c(conninfo());
        pqxx::work t(c);
        t.exec("INSERT INTO balance_mgmt.bucket (id, usage_type, remaining_value_unit, "
               "remaining_value_amount, status) VALUES ($1,'monetary','USD',$2,'active')",
               pqxx::params{id, remaining});
        t.commit();
    }

    static std::pair<double, double> amounts(const std::string& id) {
        pqxx::connection c(conninfo());
        pqxx::nontransaction t(c);
        const auto row = t.exec("SELECT remaining_value_amount::float8, "
                                "COALESCE(reserved_value_amount, 0)::float8 "
                                "FROM balance_mgmt.bucket WHERE id = $1",
                                pqxx::params{id})
                             .one_row();
        return {row[0].as<double>(), row[1].as<double>()};
    }

    std::optional<nf_test::SpawnedProcess> bm_;
};

} // namespace

TEST_F(BalanceManagementWorkerPool, ParallelReservesOnOneBucketAreAllAnsweredAndNoneIsLost) {
    provisioned_bucket("test-bmwp-many", 100.0);

    std::atomic<int> answered{0};
    std::atomic<int> completed{0};
    std::atomic<int> failed{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 16; ++i) {
        threads.emplace_back([&] {
            auto client = tls_client();
            for (int j = 0; j < 2; ++j) {
                const auto resp = reserve(client, "test-bmwp-many", 5.0);
                if (resp.status == 201) {
                    ++answered;
                }
                const auto status = status_of(resp);
                if (status == "completed") {
                    ++completed;
                } else if (status == "failed") {
                    ++failed;
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }

    EXPECT_EQ(answered.load(), 32) << "every reserve is answered 201, completed or failed";
    EXPECT_EQ(completed.load(), 20) << "32 reserves of 5 against 100: exactly 20 may complete";
    EXPECT_EQ(failed.load(), 12);
    const auto [remaining, reserved] = amounts("test-bmwp-many");
    EXPECT_DOUBLE_EQ(remaining, 0.0);
    EXPECT_DOUBLE_EQ(reserved, 100.0);
}

TEST_F(BalanceManagementWorkerPool, AReserveWaitingOnItsBucketDoesNotHoldUpAnotherBucket) {
    provisioned_bucket("test-bmwp-locked", 50.0);
    provisioned_bucket("test-bmwp-free", 50.0);

    // Hold bucket A's row lock, as a long transaction elsewhere would.
    pqxx::connection lock_conn(conninfo());
    auto lock_tx = std::make_unique<pqxx::work>(lock_conn);
    lock_tx->exec("SELECT id FROM balance_mgmt.bucket WHERE id = 'test-bmwp-locked' FOR UPDATE");
    const int lock_pid = lock_conn.backendpid();

    std::atomic<bool> a_done{false};
    sbi_core::http2::ClientResponse a_resp;
    std::thread a([&] {
        auto client = tls_client();
        a_resp = reserve(client, "test-bmwp-locked", 10.0);
        a_done = true;
    });

    // Wait until A's UPDATE is blocked on that lock inside PostgreSQL: from then on one of the
    // binary's handler threads is stuck in A's handler.
    bool a_waiting = false;
    {
        pqxx::connection probe(conninfo());
        const auto deadline = std::chrono::steady_clock::now() + nf_test::readiness_timeout(10s);
        while (!a_waiting && std::chrono::steady_clock::now() < deadline) {
            pqxx::nontransaction t(probe);
            a_waiting = t.exec("SELECT count(*) FROM pg_stat_activity WHERE $1 = ANY("
                               "pg_blocking_pids(pid))",
                               pqxx::params{lock_pid})
                            .one_field()
                            .as<int>() > 0;
            if (!a_waiting) {
                std::this_thread::sleep_for(50ms);
            }
        }
    }

    sbi_core::http2::ClientResponse b_resp;
    bool a_done_when_b_answered = true;
    if (a_waiting) {
        auto client = tls_client();
        client.set_timeouts(2s, 5s);
        b_resp = reserve(client, "test-bmwp-free", 10.0);
        a_done_when_b_answered = a_done.load();
    }

    lock_tx->commit();
    lock_tx.reset();
    a.join();

    ASSERT_TRUE(a_waiting) << "the reserve on the locked bucket never waited on its row lock";
    EXPECT_EQ(b_resp.status, 201)
        << "a reserve on another bucket was not answered within 5 s while one handler waited";
    EXPECT_EQ(status_of(b_resp), "completed") << b_resp.body;
    EXPECT_FALSE(a_done_when_b_answered) << "A must still have been waiting when B was answered";
    EXPECT_EQ(a_resp.status, 201) << a_resp.body;
    EXPECT_EQ(status_of(a_resp), "completed") << a_resp.body;
    EXPECT_DOUBLE_EQ(amounts("test-bmwp-locked").second, 10.0);
    EXPECT_DOUBLE_EQ(amounts("test-bmwp-free").second, 10.0);
}
