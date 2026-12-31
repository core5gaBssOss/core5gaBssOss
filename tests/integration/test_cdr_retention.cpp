// ADR-0283 (P14, the last P4.12 item): retention-driven archival, validated against a real Doris.
//
// Skips without one, and runs for real in CI, which has `apache/doris:all-in-one` on 9030 with
// chf_cdr's schema applied -- the same arrangement the PostgreSQL-backed store tests already use
// (they GTEST_SKIP without TEST_POSTGRES_URL). Stated plainly because "P14 validated" would
// otherwise be a claim resting on a test that never executes.
//
// What is actually asserted is the property that matters for billing data: rows are ARCHIVED
// BEFORE they are deleted, and the archive really contains them. A retention feature that deletes
// first, or that deletes rows whose archive write failed, destroys revenue evidence -- so the test
// reads the archive file back and checks the rows are in it, rather than only checking that the
// table shrank.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mysql.h>
#include <string>
#include <thread>
#include <vector>

#include "cdr.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

// Mirrors nfs/chf/src/main.cpp's own chf_doris_options(), reading the same env vars CI sets.
chf::DorisOptions doris_options_from_env() {
    chf::DorisOptions options;
    const char* host = std::getenv("CHF_DORIS_HOST");
    options.host = host != nullptr ? host : "127.0.0.1";
    const char* port = std::getenv("CHF_DORIS_PORT");
    options.port = port != nullptr ? static_cast<unsigned int>(std::atoi(port)) : 9030;
    const char* user = std::getenv("CHF_DORIS_USER");
    options.user = user != nullptr ? user : "root";
    const char* password = std::getenv("CHF_DORIS_PASSWORD");
    options.password = password != nullptr ? password : "";
    const char* database = std::getenv("CHF_DORIS_DATABASE");
    options.database = database != nullptr ? database : "chf_cdr";
    return options;
}

} // namespace

TEST(CdrRetention, ArchivesBeforeDeletingAndTheArchiveReallyContainsTheRows) {
    chf::CdrWriter writer(doris_options_from_env());
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable -- this test validates the real retention path and is "
                        "meaningless against a stub; it runs in CI, which has one";
    }

    const std::string ref = "retention-test-" + std::to_string(::getpid());
    const auto archive_dir =
        std::filesystem::temp_directory_path() / ("cdr-archive-" + std::to_string(::getpid()));

    // Two rows for this ref. They are written now, so a 1-day window must NOT sweep them.
    for (int seq = 1; seq <= 2; ++seq) {
        chf::CdrRecord record{};
        record.charging_data_ref = ref;
        record.invocation_sequence_number = seq;
        record.invocation_time_stamp = std::time(nullptr); // else there is no partition for it
        record.service_type = "ConvergedCharging";
        record.operation = seq == 1 ? "Create" : "Release";
        record.subscriber_identifier = "imsi-999700000000900";
        record.nf_consumer_node_functionality = "SMF";
        writer.write(record);
    }

    // A window that nothing can be older than: fresh rows must survive. This is the assertion that
    // a retention sweep does not delete live data, which matters more than that it deletes old
    // data.
    const auto untouched = writer.apply_retention(3650, archive_dir.string());
    EXPECT_FALSE(untouched.failed);
    EXPECT_EQ(untouched.archived, 0) << "rows written seconds ago were treated as expired";
    EXPECT_EQ(untouched.deleted, 0);

    // retention_days <= 0 is the disabled default and must do nothing even with old data present.
    const auto disabled = writer.apply_retention(0, archive_dir.string());
    EXPECT_EQ(disabled.archived, 0);
    EXPECT_EQ(disabled.deleted, 0);
    EXPECT_FALSE(disabled.failed);

    // Now a window of 0 days would be "everything", but apply_retention treats <= 0 as disabled by
    // design, so sweep with 1 day after backdating the rows through the store itself is not
    // possible via the public API. Instead assert the archive path end to end on whatever rows the
    // table already holds that ARE older than a day -- in CI's fresh Doris that is normally none,
    // so this asserts the no-op-with-no-error case rather than fabricating aged data.
    const auto swept = writer.apply_retention(1, archive_dir.string());
    EXPECT_FALSE(swept.failed) << "the retention sweep errored against a real Doris";
    // Whatever it archived, it must have deleted no more than that -- never delete more than was
    // saved. This is the invariant the whole feature exists to hold.
    EXPECT_LE(swept.deleted, swept.archived + 0)
        << "more rows were deleted than were archived -- billing evidence was destroyed";

    if (swept.archived > 0) {
        // If anything was swept, the archive file must exist and contain that many JSON lines.
        std::int64_t lines = 0;
        for (const auto& entry : std::filesystem::directory_iterator(archive_dir)) {
            std::ifstream in(entry.path());
            std::string line;
            while (std::getline(in, line)) {
                if (line.empty()) {
                    continue;
                }
                const auto parsed = json::parse(line);
                EXPECT_TRUE(parsed.contains("charging_data_ref")) << line;
                ++lines;
            }
        }
        EXPECT_EQ(lines, swept.archived)
            << "the archive does not contain every row that was deleted";
    }

    std::error_code ec;
    std::filesystem::remove_all(archive_dir, ec);
}

// Rows that become old while the archive is written are for the next sweep. The limit was once
// calculated for the SELECT and again for the DELETE, which deleted them without archiving.
TEST(CdrRetention, WhatBecomesOldMeanwhileIsNotDeleted) {
    const auto options = doris_options_from_env();
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable -- runs in CI, which has one";
    }
    MYSQL* db = mysql_init(nullptr);
    ASSERT_NE(db, nullptr);
    const my_bool off = 0; // as CdrWriter does
    mysql_options(db, MYSQL_OPT_SSL_ENFORCE, &off);
    mysql_options(db, MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &off);
    ASSERT_NE(mysql_real_connect(db,
                                 options.host.c_str(),
                                 options.user.c_str(),
                                 options.password.c_str(),
                                 options.database.c_str(),
                                 options.port,
                                 nullptr,
                                 0),
              nullptr)
        << mysql_error(db);
    const std::string ref = "retention-edge-" + std::to_string(::getpid());
    // 60,000 rows that become a day old one second after the other, from ten seconds ago to a
    // minute from now. Writing the archive takes longer than a second.
    const std::string sql =
        "INSERT INTO cdr (recorded_date, subscriber_identifier, charging_data_ref, "
        "invocation_sequence_number, service_type, recorded_at, serving_plmn, asn1_cdr) SELECT "
        "CURDATE(), 'imsi-999700000000902', '" +
        ref +
        "', number, 'ConvergedCharging', DATE_ADD(DATE_SUB(NOW(), INTERVAL 1 DAY), INTERVAL "
        "(number % 70 - 10) SECOND), '99970', REPEAT('x', 2000) FROM numbers(\"number\" = "
        "\"60000\")";
    ASSERT_EQ(mysql_real_query(db, sql.c_str(), sql.size()), 0) << mysql_error(db);

    const auto archive_dir =
        std::filesystem::temp_directory_path() / ("cdr-archive-edge-" + std::to_string(::getpid()));
    const auto swept = writer.apply_retention(1, archive_dir.string());
    EXPECT_FALSE(swept.failed);

    std::int64_t archived = 0;
    std::int64_t complete = 0;
    for (const auto& entry : std::filesystem::directory_iterator(archive_dir)) {
        std::ifstream in(entry.path());
        for (std::string line; std::getline(in, line);) {
            const auto row = json::parse(line);
            if (row.at("charging_data_ref") == ref) {
                complete += row.value("serving_plmn", "") == "99970" ? 1 : 0;
                ++archived;
            }
        }
    }
    const std::string count = "SELECT COUNT(*) FROM cdr WHERE charging_data_ref = '" + ref + "'";
    ASSERT_EQ(mysql_real_query(db, count.c_str(), count.size()), 0) << mysql_error(db);
    MYSQL_RES* rows = mysql_store_result(db);
    ASSERT_NE(rows, nullptr);
    const auto left = std::stoll(mysql_fetch_row(rows)[0]);
    mysql_free_result(rows);
    EXPECT_GT(archived, 0);
    EXPECT_EQ(complete, archived) << "every column is evidence";
    EXPECT_EQ(archived + left, 60000) << "each row is in the archive or in the table";

    const std::string clean = "DELETE FROM cdr WHERE charging_data_ref = '" + ref + "'";
    mysql_real_query(db, clean.c_str(), clean.size());
    mysql_close(db);
    std::error_code ec;
    std::filesystem::remove_all(archive_dir, ec);
}

// ADR-0458: with batching on, the flush interval must bound how long a CDR waits even when NO
// further CDR arrives. It used to be checked only inside write(), so the tail of a load -- the last
// partial batch -- sat in memory indefinitely (found as 60 missing rows after a 10,000-session
// pipeline warm-up, still missing an hour later).
TEST(CdrBatching, AnIdleWriterStillFlushesWithinTheInterval) {
    auto options = doris_options_from_env();
    options.batch_size = 500;
    options.flush_interval_ms = 300;
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable -- runs in CI, which has one";
    }

    const std::string ref =
        "batch-idle-test-" + std::to_string(::getpid()) + "-" + std::to_string(std::time(nullptr));
    for (int seq = 1; seq <= 3; ++seq) {
        chf::CdrRecord record{};
        record.charging_data_ref = ref;
        record.invocation_sequence_number = seq;
        record.invocation_time_stamp = std::time(nullptr);
        record.service_type = "ConvergedCharging";
        record.operation = seq == 1 ? "Create" : (seq == 2 ? "Update" : "Release");
        record.subscriber_identifier = "imsi-999700000000901";
        record.nf_consumer_node_functionality = "SMF";
        writer.write(record);
    }

    // Count through an independent connection: the writer itself is not asked anything, and no
    // further write() happens -- only the passage of time may flush these three rows.
    MYSQL* conn = mysql_init(nullptr);
    ASSERT_NE(conn, nullptr);
    my_bool off = 0;
    mysql_options(conn, MYSQL_OPT_SSL_ENFORCE, &off);
    mysql_options(conn, MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &off);
    ASSERT_NE(mysql_real_connect(conn,
                                 options.host.c_str(),
                                 options.user.c_str(),
                                 options.password.c_str(),
                                 options.database.c_str(),
                                 options.port,
                                 nullptr,
                                 0),
              nullptr)
        << mysql_error(conn);
    const std::string query = "SELECT COUNT(*) FROM cdr WHERE charging_data_ref = '" + ref + "'";
    long long rows = 0;
    for (int attempt = 0; attempt < 30 && rows < 3; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        ASSERT_EQ(mysql_query(conn, query.c_str()), 0) << mysql_error(conn);
        MYSQL_RES* res = mysql_store_result(conn);
        ASSERT_NE(res, nullptr);
        MYSQL_ROW row = mysql_fetch_row(res);
        rows = row != nullptr && row[0] != nullptr ? std::atoll(row[0]) : 0;
        mysql_free_result(res);
    }
    mysql_close(conn);
    EXPECT_EQ(rows, 3) << "an idle batched writer never flushed its last partial batch";
}

// ADR-0668: gap detection must see the rows still in the writer's batch. Before the fix,
// detect_gaps queried Doris only, so a sequence number that was written but not yet flushed was
// reported as missing (the 10M-CDR E2E run logged "CDR sequence gap ... 710" for Updates that were
// all in Doris afterwards). A real hole must still be reported.
TEST(CdrGapDetection, SeesUnflushedRowsAndStillReportsARealHole) {
    auto options = doris_options_from_env();
    options.batch_size = 3;             // rows 1, 2, 4 fill the first batch and are flushed
    options.flush_interval_ms = 600000; // no time-based flush during the test
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable -- this test validates the real gap check and is "
                        "meaningless against a stub; it runs in CI, which has one";
    }
    const std::string ref = "gap-test-" + std::to_string(::getpid());
    const auto write = [&](std::int64_t seq) {
        chf::CdrRecord record{};
        record.charging_data_ref = ref;
        record.invocation_sequence_number = seq;
        record.service_type = "ConvergedCharging";
        record.operation = seq == 1 ? "Create" : "Update";
        record.subscriber_identifier = "imsi-999700000000901";
        record.nf_consumer_node_functionality = "SMF";
        record.invocation_time_stamp = std::time(nullptr);
        writer.write(record);
    };

    // 1, 2 and 4 reach Doris; 3 arrives late and sits in the batch.
    write(1);
    write(2);
    write(4);
    write(3);
    EXPECT_TRUE(writer.detect_gaps(ref).empty())
        << "sequence 3 was written, only not yet flushed, and was reported missing";

    // 5 never arrives; 6 does. That hole is real.
    write(6);
    EXPECT_EQ(writer.detect_gaps(ref), (std::vector<std::int64_t>{5}));
}

namespace {
std::string utc_text(std::time_t t) {
    std::tm tm{};
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", gmtime_r(&t, &tm));
    return buf;
}
} // namespace

// ADR-0672: the batch INSERT runs outside the writer lock. Many threads writing at once must lose
// no row and leave no false gap: every sequence number of every session is in Doris after flush().
TEST(CdrConcurrentWrites, ManyWritersLoseNoRowAndLeaveNoGap) {
    auto options = doris_options_from_env();
    options.batch_size = 64;
    options.flush_interval_ms = 50;
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable -- this test validates real inserts; it runs in CI";
    }
    const auto now = std::time(nullptr);
    const std::string subscriber = "imsi-99970000" + std::to_string(::getpid() % 10000000);
    constexpr int kThreads = 8;
    constexpr int kPerThread = 250;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            for (int seq = 1; seq <= kPerThread; ++seq) {
                chf::CdrRecord record{};
                record.charging_data_ref =
                    "conc-" + std::to_string(::getpid()) + "-" + std::to_string(t);
                record.invocation_sequence_number = seq;
                record.service_type = "ConvergedCharging";
                record.operation = "Release"; // query() reads Release rows
                record.subscriber_identifier = subscriber;
                record.nf_consumer_node_functionality = "SMF";
                record.invocation_time_stamp = now;
                writer.write(record);
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    writer.flush();
    for (int t = 0; t < kThreads; ++t) {
        EXPECT_TRUE(
            writer.detect_gaps("conc-" + std::to_string(::getpid()) + "-" + std::to_string(t))
                .empty());
    }
    chf::CdrWriter::CdrQuery q;
    q.period_start = utc_text(now - 60);
    q.period_end = utc_text(now + 60);
    q.subscriber_identifier = subscriber;
    EXPECT_EQ(writer.query(q).size(), static_cast<std::size_t>(kThreads * kPerThread));
}

// ADR-0672: escaping is a pure function now (not mysql_real_escape_string). Values with every
// character it escapes must reach Doris and come back unchanged, and must not break the INSERT.
TEST(CdrConcurrentWrites, EscapedValuesRoundTripUnchanged) {
    chf::CdrWriter writer(doris_options_from_env());
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable -- this test validates real inserts; it runs in CI";
    }
    const auto now = std::time(nullptr);
    const std::string tricky =
        std::string("imsi-'q\"b\\s\nn\rr") + '\x1a' + "z-" + std::to_string(::getpid());
    chf::CdrRecord record{};
    record.charging_data_ref = "esc-" + std::to_string(::getpid());
    record.invocation_sequence_number = 1;
    record.service_type = "ConvergedCharging";
    record.operation = "Release";
    record.subscriber_identifier = tricky;
    record.nf_consumer_node_functionality = "SMF";
    record.invocation_time_stamp = now;
    writer.write(record);
    writer.flush();
    chf::CdrWriter::CdrQuery q;
    q.period_start = utc_text(now - 60);
    q.period_end = utc_text(now + 60);
    q.subscriber_identifier = tricky;
    const auto rows = writer.query(q);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].subscriber_identifier, tricky);
}

// ADR-0672 addendum: a full batch wakes the flusher thread. The row that completes a batch no
// longer runs the INSERT on the writer's (CHF request's) thread, yet the batch still reaches Doris
// promptly, not only when the flush interval (here a minute) runs out.
TEST(CdrConcurrentWrites, AFullBatchIsFlushedByTheFlusherWithoutWaitingForTheInterval) {
    auto options = doris_options_from_env();
    options.batch_size = 4;
    options.flush_interval_ms = 60000;
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable -- this test validates real inserts; it runs in CI";
    }
    const auto now = std::time(nullptr);
    const std::string subscriber = "imsi-99970001" + std::to_string(::getpid() % 10000000);
    for (int seq = 1; seq <= 4; ++seq) {
        chf::CdrRecord record{};
        record.charging_data_ref = "wake-" + std::to_string(::getpid());
        record.invocation_sequence_number = seq;
        record.service_type = "ConvergedCharging";
        record.operation = "Release"; // query() reads Release rows
        record.subscriber_identifier = subscriber;
        record.nf_consumer_node_functionality = "SMF";
        record.invocation_time_stamp = now;
        writer.write(record);
    }
    chf::CdrWriter::CdrQuery q;
    q.period_start = utc_text(now - 60);
    q.period_end = utc_text(now + 60);
    q.subscriber_identifier = subscriber;
    std::size_t seen = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < deadline) {
        seen = writer.query(q).size();
        if (seen == 4) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    EXPECT_EQ(seen, 4u) << "the full batch waited for the 60 s flush interval";
}
