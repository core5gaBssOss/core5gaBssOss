// ADR-0829: CDRs written while Doris is away are kept and stored once it is back. The CHF's real
// CdrWriter against a real Doris, through a relay this test cuts and restores -- what a Doris
// restart looks like to its client.

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "cdr.hpp"
#include "cdr_journal.hpp"
#include "cdr_loader.hpp"

#include <gtest/gtest.h>

namespace {
std::atomic<int> files_forced_to_disk = 0;
std::atomic<int> cdr_inserts = 0;
} // namespace

// In place of the C library's, to count the calls (ADR-0961).
extern "C" int fdatasync(int fd) {
    ++files_forced_to_disk;
    return static_cast<int>(::syscall(SYS_fdatasync, fd));
}

// The linker sends the writer's calls here (--wrap).
extern "C" int __real_mysql_real_query(MYSQL* mysql, const char* query, unsigned long length);
extern "C" int __wrap_mysql_real_query(MYSQL* mysql, const char* query, unsigned long length) {
    if (std::string_view(query, length).starts_with("INSERT INTO cdr ")) {
        ++cdr_inserts;
    }
    return __real_mysql_real_query(mysql, query, length);
}

namespace {

using boost::asio::ip::tcp;
using namespace std::chrono_literals;

std::string env_or(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return value != nullptr ? value : fallback;
}

class Relay {
public:
    Relay(std::string host, std::string port) : host_(std::move(host)), port_(std::move(port)) {
        restore();
    }
    ~Relay() { cut(); }
    Relay(const Relay&) = delete;
    Relay& operator=(const Relay&) = delete;

    std::uint16_t port() const { return local_port_; }

    // Closes every connection and the listening port.
    void cut() {
        open_ = false;
        boost::system::error_code ignored;
        tcp::socket waker(ioc_); // ends the blocking accept
        waker.connect({boost::asio::ip::address_v4::loopback(), local_port_}, ignored);
        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }
        for (auto& socket : sockets_) {
            socket->shutdown(tcp::socket::shutdown_both, ignored);
        }
        pumps_.clear(); // joins
        sockets_.clear();
    }

    void restore() {
        tcp::acceptor acceptor(ioc_);
        const tcp::endpoint local(boost::asio::ip::address_v4::loopback(), local_port_);
        acceptor.open(local.protocol());
        acceptor.set_option(tcp::acceptor::reuse_address(true));
        acceptor.bind(local);
        acceptor.listen();
        local_port_ = acceptor.local_endpoint().port();
        open_ = true;
        accept_thread_ = std::thread([this, a = std::move(acceptor)]() mutable {
            for (;;) {
                auto client = std::make_shared<tcp::socket>(ioc_);
                a.accept(*client);
                if (!open_) {
                    return;
                }
                auto server = std::make_shared<tcp::socket>(ioc_);
                tcp::resolver resolver(ioc_);
                boost::system::error_code ec;
                for (const auto& address : resolver.resolve(host_, port_)) {
                    server->close(ec);
                    server->connect(address, ec);
                    if (!ec) {
                        break;
                    }
                }
                if (ec) {
                    continue;
                }
                sockets_.push_back(client);
                sockets_.push_back(server);
                pumps_.emplace_back([client, server] { pump(*client, *server); });
                pumps_.emplace_back([client, server] { pump(*server, *client); });
            }
        });
    }

private:
    static void pump(tcp::socket& from, tcp::socket& to) {
        std::array<char, 16384> data{};
        boost::system::error_code ec;
        while (!ec) {
            const auto n = from.read_some(boost::asio::buffer(data), ec);
            if (n > 0) {
                boost::system::error_code write_ec;
                boost::asio::write(to, boost::asio::buffer(data, n), write_ec);
                if (write_ec) {
                    break;
                }
            }
        }
        to.shutdown(tcp::socket::shutdown_both, ec);
    }

    std::string host_;
    std::string port_;
    std::uint16_t local_port_ = 0;
    boost::asio::io_context ioc_;
    std::atomic<bool> open_{false};
    std::thread accept_thread_;
    std::vector<std::shared_ptr<tcp::socket>> sockets_;
    std::vector<std::jthread> pumps_;
};

// ADR-0892: where Doris takes a Stream Load; the CHF's own setting, with one address.
std::string load_url() {
    return nlohmann::json::parse(env_or("CHF_DORIS_LOAD_URLS", R"(["http://127.0.0.1:8040"])"))
        .at(0);
}

chf::DorisOptions doris_options() {
    chf::DorisOptions options;
    options.host = env_or("CHF_DORIS_HOST", "127.0.0.1");
    options.port = static_cast<std::uint16_t>(std::atoi(env_or("CHF_DORIS_PORT", "9030").c_str()));
    options.user = env_or("CHF_DORIS_USER", "root");
    options.password = env_or("CHF_DORIS_PASSWORD", "");
    options.database = env_or("CHF_DORIS_DATABASE", "chf_cdr");
    return options;
}

// Writes ten CDRs before, ten during and ten after an outage, and reads them back from Doris.
void write_through_an_outage(int batch_size,
                             int buffer_rows,
                             std::size_t expected,
                             const std::string& journal_dir = "",
                             bool by_load = false) {
    const auto direct = doris_options();
    chf::CdrWriter reader(direct);
    if (!reader.is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    Relay relay(direct.host, std::to_string(direct.port));
    auto options = direct;
    options.host = "127.0.0.1";
    options.port = relay.port();
    std::optional<Relay> load_relay;
    if (by_load) {
        const auto url = load_url();
        const auto colon = url.rfind(':');
        load_relay.emplace(url.substr(7, colon - 7), url.substr(colon + 1));
        options.load_urls = {"http://127.0.0.1:" + std::to_string(load_relay->port())};
    }
    options.batch_size = batch_size;
    options.flush_interval_ms = 200;
    options.outage_buffer_rows = buffer_rows;
    options.journal_dir = journal_dir;
    chf::CdrWriter writer(options);
    ASSERT_TRUE(writer.is_connected());

    const auto subscriber = "outage-" + std::to_string(::getpid()) + "-" +
                            std::to_string(batch_size) + "-" + std::to_string(buffer_rows) +
                            (journal_dir.empty() ? "" : "-journal") + (by_load ? "-load" : "");
    const auto now = std::time(nullptr);
    int sequence = 0;
    const auto write_ten = [&] {
        for (int i = 0; i < 10; ++i) {
            chf::CdrRecord record{};
            record.charging_data_ref = subscriber;
            record.invocation_sequence_number = ++sequence;
            record.service_type = "ConvergedCharging";
            record.operation = "Release"; // the rows query() returns
            record.subscriber_identifier = subscriber;
            record.nf_consumer_node_functionality = "SMF";
            record.invocation_time_stamp = now;
            writer.write(record);
        }
    };
    const auto stored = [&] {
        const auto text = [](std::time_t t) {
            std::tm tm{};
            char out[32];
            std::strftime(out, sizeof(out), "%Y-%m-%d %H:%M:%S", gmtime_r(&t, &tm));
            return std::string(out);
        };
        chf::CdrWriter::CdrQuery query;
        query.period_start = text(now - 60);
        query.period_end = text(now + 60);
        query.subscriber_identifier = subscriber;
        return reader.query(query).size();
    };
    const auto eventually_stored = [&](std::size_t count) {
        for (int i = 0; i < 200 && stored() < count; ++i) {
            std::this_thread::sleep_for(100ms);
        }
        return stored();
    };

    write_ten();
    ASSERT_EQ(eventually_stored(10), 10u);

    relay.cut();
    if (load_relay) {
        load_relay->cut();
    }
    const auto start = std::chrono::steady_clock::now();
    write_ten();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 3s) << "writers wait for Doris";
    std::this_thread::sleep_for(1500ms); // at least one retry against the closed port
    EXPECT_EQ(stored(), 10u);
    EXPECT_TRUE(writer.detect_gaps(subscriber).empty()) << "held CDRs reported as missing";

    relay.restore();
    if (load_relay) {
        load_relay->restore();
    }
    EXPECT_EQ(eventually_stored(expected - 10), expected - 10);
    write_ten();
    EXPECT_EQ(eventually_stored(expected), expected);
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(stored(), expected) << "a CDR is in Doris twice";
}

} // namespace

TEST(CdrDorisOutage, UnbatchedCdrsWrittenWhileDorisIsAwayAreStoredLater) {
    write_through_an_outage(/*batch_size=*/1, /*buffer_rows=*/1000, 30);
}

TEST(CdrDorisOutage, BatchedCdrsWrittenWhileDorisIsAwayAreStoredLater) {
    write_through_an_outage(/*batch_size=*/4, /*buffer_rows=*/1000, 30);
}

TEST(CdrDorisOutage, LoadedCdrsWrittenWhileDorisIsAwayAreStoredLater) {
    write_through_an_outage(/*batch_size=*/4, /*buffer_rows=*/1000, 30, "", /*by_load=*/true);
}

TEST(CdrDorisOutage, PastTheBufferTheOldestCdrsAreLost) {
    write_through_an_outage(/*batch_size=*/1, /*buffer_rows=*/6, 26);
}

// ADR-0858: released sessions are checked for missing CDRs in the background. check() returns at
// once with Doris away, nothing is reported while rows are held, and after the outage exactly the
// session with a hole is reported, once.
TEST(CdrDorisOutage, SessionsReleasedDuringAnOutageAreCheckedForGapsAfterIt) {
    const auto direct = doris_options();
    if (!chf::CdrWriter(direct).is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    Relay relay(direct.host, std::to_string(direct.port));
    auto options = direct;
    options.host = "127.0.0.1";
    options.port = relay.port();
    options.batch_size = 100;
    options.flush_interval_ms = 200;
    chf::CdrWriter writer(options);
    ASSERT_TRUE(writer.is_connected());

    std::mutex mutex;
    std::vector<std::pair<std::string, std::vector<std::int64_t>>> reported;
    const auto reports = [&] {
        const std::lock_guard<std::mutex> lock(mutex);
        return reported;
    };
    chf::CdrGapChecker checker(
        writer,
        [&](const std::string& ref, const std::vector<std::int64_t>& missing) {
            const std::lock_guard<std::mutex> lock(mutex);
            reported.emplace_back(ref, missing);
        },
        100ms);
    const auto prefix = "gapcheck-" + std::to_string(::getpid());
    const auto release_session = [&](const std::string& ref, std::vector<std::int64_t> numbers) {
        for (const auto number : numbers) {
            chf::CdrRecord record{};
            record.charging_data_ref = ref;
            record.invocation_sequence_number = number;
            record.service_type = "ConvergedCharging";
            record.operation = "Update";
            record.subscriber_identifier = prefix;
            record.nf_consumer_node_functionality = "SMF";
            record.invocation_time_stamp = std::time(nullptr);
            writer.write(record);
        }
        checker.check(ref);
    };

    relay.cut();
    const auto start = std::chrono::steady_clock::now();
    release_session(prefix + "-whole", {1, 2, 3});
    release_session(prefix + "-hole", {1, 2, 4});
    EXPECT_LT(std::chrono::steady_clock::now() - start, 3s) << "a release waits for Doris";
    std::this_thread::sleep_for(1500ms);
    EXPECT_TRUE(reports().empty()) << "held CDRs reported as missing";

    relay.restore();
    for (int i = 0; i < 200 && reports().empty(); ++i) {
        std::this_thread::sleep_for(100ms);
    }
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(
        reports(),
        (std::vector<std::pair<std::string, std::vector<std::int64_t>>>{{prefix + "-hole", {3}}}));
}

namespace {

class TempDir {
public:
    TempDir() {
        std::string name = (std::filesystem::temp_directory_path() / "cdr-journal-XXXXXX").string();
        path_ = ::mkdtemp(name.data());
    }
    ~TempDir() { std::filesystem::remove_all(path_); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    std::string path() const { return path_.string(); }
    std::size_t segments() const {
        std::size_t count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(path_)) {
            count += entry.path().extension() == ".rows" ? 1 : 0;
        }
        return count;
    }

private:
    std::filesystem::path path_;
};

void write_releases(chf::CdrWriter& writer, const std::string& subscriber, int from, int to) {
    for (int i = from; i <= to; ++i) {
        chf::CdrRecord record{};
        record.charging_data_ref = subscriber;
        record.invocation_sequence_number = i;
        record.service_type = "ConvergedCharging";
        record.operation = "Release";
        record.subscriber_identifier = subscriber;
        record.nf_consumer_node_functionality = "SMF";
        record.service_charging_information = R"({"text":"it's a \\ and\na line"})";
        record.invocation_time_stamp = std::time(nullptr);
        writer.write(record);
    }
}

std::size_t releases_in_doris(chf::CdrWriter& reader, const std::string& subscriber) {
    const auto text = [](std::time_t t) {
        std::tm tm{};
        char out[32];
        std::strftime(out, sizeof(out), "%Y-%m-%d %H:%M:%S", gmtime_r(&t, &tm));
        return std::string(out);
    };
    chf::CdrWriter::CdrQuery query;
    query.period_start = text(std::time(nullptr) - 600);
    query.period_end = text(std::time(nullptr) + 60);
    query.subscriber_identifier = subscriber;
    return reader.query(query).size();
}

} // namespace

// ADR-0861: Doris is away and the CHF is killed (SIGKILL). The next CHF sends what the first one
// had not stored: nothing is missing and nothing is there twice.
TEST(CdrJournal, CdrsOfAChfKilledDuringAnOutageAreStoredByTheNextOne) {
    const auto direct = doris_options();
    if (!chf::CdrWriter(direct).is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    const TempDir dir;
    const auto subscriber = "killed-" + std::to_string(::getpid());
    int to_child[2];
    int to_parent[2];
    ASSERT_EQ(::pipe(to_child), 0);
    ASSERT_EQ(::pipe(to_parent), 0);
    const pid_t child = ::fork(); // before the relay's threads
    ASSERT_GE(child, 0);
    if (child == 0) {
        std::uint16_t port = 0;
        if (::read(to_child[0], &port, sizeof(port)) != sizeof(port)) {
            ::_exit(1);
        }
        auto options = direct;
        options.host = "127.0.0.1";
        options.port = port;
        options.batch_size = 4;
        options.flush_interval_ms = 200;
        options.outage_buffer_rows = 6;
        options.journal_dir = dir.path();
        chf::CdrWriter writer(options);
        char step = writer.is_connected() ? 'c' : 'x';
        write_releases(writer, subscriber, 1, 10);
        writer.flush();
        (void)!::write(to_parent[1], &step, 1);
        (void)!::read(to_child[0], &step, 1); // the relay is cut
        write_releases(writer, subscriber, 11, 30);
        (void)!::write(to_parent[1], &step, 1);
        for (;;) {
            ::pause();
        }
    }
    {
        Relay relay(direct.host, std::to_string(direct.port));
        const auto port = relay.port();
        ASSERT_EQ(::write(to_child[1], &port, sizeof(port)), static_cast<ssize_t>(sizeof(port)));
        char step = 0;
        ASSERT_EQ(::read(to_parent[0], &step, 1), 1);
        ASSERT_EQ(step, 'c');
        relay.cut();
        ASSERT_EQ(::write(to_child[1], &step, 1), 1);
        ASSERT_EQ(::read(to_parent[0], &step, 1), 1);
        ASSERT_EQ(::kill(child, SIGKILL), 0);
        ASSERT_EQ(::waitpid(child, nullptr, 0), child);
    }
    for (const int fd : {to_child[0], to_child[1], to_parent[0], to_parent[1]}) {
        ::close(fd);
    }
    chf::CdrWriter reader(direct);
    ASSERT_EQ(releases_in_doris(reader, subscriber), 10u);
    ASSERT_GT(dir.segments(), 0u);

    auto options = direct;
    options.flush_interval_ms = 200;
    options.journal_dir = dir.path();
    chf::CdrWriter next(options);
    ASSERT_TRUE(next.is_connected());
    for (int i = 0; i < 100 && dir.segments() > 0; ++i) {
        std::this_thread::sleep_for(100ms);
    }
    EXPECT_EQ(releases_in_doris(reader, subscriber), 30u);
    EXPECT_EQ(dir.segments(), 0u) << "stored rows stay in the journal";
    EXPECT_TRUE(next.detect_gaps(subscriber).empty());
}

// ADR-0861: a burst larger than the outage buffer, while Doris works. The buffer bounds what is
// held during an outage; it is no reason to lose a record when there is none.
TEST(CdrDorisOutage, ABurstPastTheBufferLosesNothingWhileDorisWorks) {
    auto options = doris_options();
    options.batch_size = 4;
    options.flush_interval_ms = 200;
    options.outage_buffer_rows = 6;
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    const auto subscriber = "burst-" + std::to_string(::getpid());
    write_releases(writer, subscriber, 1, 60);
    writer.flush();
    EXPECT_EQ(releases_in_doris(writer, subscriber), 60u);
}

// The outage of CdrDorisOutage.PastTheBufferTheOldestCdrsAreLost, with the journal: none is lost.
TEST(CdrJournal, PastTheBufferNoCdrIsLost) {
    const TempDir dir;
    write_through_an_outage(/*batch_size=*/1, /*buffer_rows=*/6, 30, dir.path());
}

TEST(CdrJournal, KeepsWholeRowsAndOneOwner) {
    const TempDir dir;
    {
        chf::CdrJournal journal(dir.path());
        EXPECT_THROW(chf::CdrJournal second(dir.path()), std::runtime_error);
        EXPECT_NE(journal.append("(1, 'a\nb')"), 0u);
        const auto segment = journal.append("(2)");
        journal.done(segment); // one of the two is stored
    }
    std::string file;
    for (const auto& entry : std::filesystem::directory_iterator(dir.path())) {
        if (entry.path().extension() == ".rows") {
            file = entry.path().string();
        }
    }
    ASSERT_FALSE(file.empty());
    std::ofstream(file, std::ios::app) << "9\n(3, 'c"; // cut off by a crash

    chf::CdrJournal journal(dir.path());
    EXPECT_TRUE(journal.has_rows_only_on_disk());
    const auto left = journal.next_to_replay();
    ASSERT_TRUE(left.has_value());
    EXPECT_EQ(left->rows, (std::vector<std::string>{"(1, 'a\nb')", "(2)"}));
    EXPECT_TRUE(std::filesystem::exists(file + ".damaged"));
    journal.replayed(left->id);
    EXPECT_FALSE(journal.has_rows_only_on_disk());
    EXPECT_FALSE(std::filesystem::exists(file));
}

// All rows of a segment are stored: its file goes away, so the disk does not fill in normal work.
TEST(CdrJournal, StoredSegmentsAreDeleted) {
    const TempDir dir;
    chf::CdrJournal journal(dir.path(), /*segment_bytes=*/100);
    std::vector<std::uint64_t> held;
    for (int i = 0; i < 50; ++i) {
        held.push_back(journal.append("(0123456789012345678901234567890123456789)"));
    }
    EXPECT_GT(dir.segments(), 10u);
    for (const auto segment : held) {
        journal.done(segment);
    }
    EXPECT_LE(dir.segments(), 1u);
    EXPECT_FALSE(journal.has_rows_only_on_disk());
}

// ADR-0889: with a journal the CDR is on disk when write() returns, so the charging answer does not
// wait for Doris. The billing query sees the CDRs that still wait for their batch.
TEST(CdrDorisOutage, WithAJournalNoChargingAnswerWaitsForDoris) {
    const TempDir dir;
    auto options = doris_options();
    options.batch_size = 0; // the CHF's default
    options.flush_interval_ms = 60000;
    options.journal_dir = dir.path();
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    const auto subscriber = "waits-" + std::to_string(::getpid());
    write_releases(writer, subscriber, 1, 20);
    EXPECT_EQ(dir.segments(), 1u) << "nothing on disk for the CDRs that Doris does not have";
    // The writer's own thread may already have sent the first ones.
    EXPECT_GE(writer.flush(), 10u) << "written to Doris one by one, inside the charging request";

    write_releases(writer, subscriber, 21, 30);
    EXPECT_EQ(releases_in_doris(writer, subscriber), 30u);
}

// ADR-0961: a host that loses power loses about a second of CDRs, however seldom Doris is written
// to.
TEST(CdrDorisOutage, TheJournalIsOnDiskLongBeforeDorisIsWrittenTo) {
    const TempDir dir;
    auto options = doris_options();
    options.batch_size = 1000;
    options.flush_interval_ms = 60000;
    options.journal_dir = dir.path();
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    const auto before = files_forced_to_disk.load();
    write_releases(writer, "on-disk-" + std::to_string(::getpid()), 1, 1);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (files_forced_to_disk == before && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_GT(files_forced_to_disk.load(), before);
    EXPECT_EQ(dir.segments(), 1U) << "it is in Doris already, so this test shows nothing";
}

// ADR-0961: with rows arriving all the time, Doris still gets one request per interval, the journal
// goes to the disk in between, and a bill does not wait until the traffic ends.
TEST(CdrDorisOutage, UnderTrafficTheIntervalHolds) {
    const TempDir dir;
    auto options = doris_options();
    options.batch_size = 1000;
    options.flush_interval_ms = 2000;
    options.journal_dir = dir.path();
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    const auto subscriber = "traffic-" + std::to_string(::getpid());
    std::atomic<bool> stop = false;
    std::atomic<int> written = 0;
    std::thread traffic([&] {
        while (!stop) {
            const int next = written + 1;
            write_releases(writer, subscriber, next, next);
            written = next;
            std::this_thread::sleep_for(2ms);
        }
    });
    const auto inserts = cdr_inserts.load();
    const auto forced = files_forced_to_disk.load();
    std::this_thread::sleep_for(8s);
    EXPECT_GE(cdr_inserts - inserts, 2);
    EXPECT_LE(cdr_inserts - inserts, 5);
    EXPECT_GE(files_forced_to_disk - forced, 6);

    const auto before_the_bill = cdr_inserts.load();
    const auto expected = static_cast<std::size_t>(written.load());
    EXPECT_GE(releases_in_doris(writer, subscriber), expected);
    EXPECT_LE(cdr_inserts - before_the_bill, 3);
    stop = true;
    traffic.join();
}

// ADR-0965: sessions end all the time, and the search for their missing CDRs does not make many
// small requests of what the interval collects. Each session is still checked.
TEST(CdrDorisOutage, SessionsThatEndAllTheTimeDoNotShortenTheInterval) {
    const TempDir dir;
    auto options = doris_options();
    options.batch_size = 1000;
    options.flush_interval_ms = 2000;
    options.journal_dir = dir.path();
    chf::CdrWriter writer(options);
    if (!writer.is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    EXPECT_EQ(writer.flush_interval(), 2s);
    EXPECT_EQ(writer.batch_size(), 1000);
    const auto prefix = "ending-" + std::to_string(::getpid()) + "-";
    std::atomic<int> gaps = 0;
    int ended = 0;
    const auto inserts = cdr_inserts.load();
    {
        chf::CdrGapChecker checker(
            writer,
            [&](const std::string&, const std::vector<std::int64_t>& missing) {
                gaps += missing == std::vector<std::int64_t>{2} ? 1 : 1000;
            },
            writer.flush_interval());
        // At least 8 s, and on a slow machine until the first check was made.
        const auto start = std::chrono::steady_clock::now();
        std::chrono::duration<double> taken{0};
        for (; taken < 8s || (gaps.load() == 0 && taken < 60s); ++ended) {
            const auto ref = prefix + std::to_string(ended);
            write_releases(writer, ref, 1, 1);
            write_releases(writer, ref, 3, 3); // CDR 2 is missing
            checker.check(ref);
            taken = std::chrono::steady_clock::now() - start;
            std::this_thread::sleep_for(5ms);
        }
        EXPECT_LE(cdr_inserts - inserts, 2 + taken.count())
            << "more than two requests per interval";
        EXPECT_GT(gaps.load(), 0) << "nothing is checked while there is traffic";
    }
    EXPECT_EQ(gaps.load(), ended);
}

// ADR-0892, for both ways into Doris.
class CdrLoading : public testing::TestWithParam<bool> {
protected:
    void SetUp() override {
        options = doris_options();
        if (!chf::CdrWriter(options).is_connected()) {
            GTEST_SKIP() << "no Doris reachable; CI has one";
        }
        if (GetParam()) {
            options.load_urls = {load_url()};
        }
        options.batch_size = 1000;
        options.flush_interval_ms = 60000;
        options.journal_dir = dir.path();
        subscriber = std::string("loading-") + (GetParam() ? "load-" : "insert-") +
                     testing::UnitTest::GetInstance()->current_test_info()->name() + "-" +
                     std::to_string(::getpid());
        subscriber = subscriber.substr(0, 120);
    }
    chf::CdrRecord record(std::int64_t number) const {
        chf::CdrRecord r{};
        r.charging_data_ref = "ref-" + std::to_string(::getpid());
        r.invocation_sequence_number = number;
        r.service_type = "ConvergedCharging";
        r.operation = "Release";
        r.subscriber_identifier = subscriber;
        r.nf_consumer_node_functionality = "SMF";
        r.invocation_time_stamp = std::time(nullptr);
        return r;
    }
    std::string refused() const {
        std::ifstream file(dir.path() + "/refused.sql");
        return {std::istreambuf_iterator<char>(file), {}};
    }

    TempDir dir;
    chf::DorisOptions options;
    std::string subscriber;
};
INSTANTIATE_TEST_SUITE_P(Ways, CdrLoading, testing::Bool(), [](const auto& way) {
    return way.param ? "StreamLoad" : "Insert";
});

// One charging request with usage of two rating groups. Before, the second record replaced the
// first. Sent again, neither is there twice.
TEST_P(CdrLoading, TwoServicesOfOneRequestAreTwoRecords) {
    chf::CdrWriter writer(options);
    for (int time = 0; time < 2; ++time) {
        for (const int rating_group : {1, 2}) {
            auto r = record(2);
            r.rating_group = rating_group;
            r.used_total_volume = 1000U * static_cast<unsigned>(rating_group);
            r.reserved_cost = 0.04131869;
            r.reserved_cost_currency = "EUR";
            r.is_roaming = true;
            r.serving_plmn = "999-70";
            writer.write(r);
        }
        writer.flush();
    }
    chf::CdrWriter::CdrQuery query{
        "2000-01-01 00:00:00", "2100-01-01 00:00:00", subscriber, {}, {}};
    auto found = writer.query(query);
    ASSERT_EQ(found.size(), 2U);
    std::ranges::sort(found, {}, &chf::CdrRecord::rating_group);
    for (const auto& r : found) {
        EXPECT_EQ(r.used_total_volume, 1000U * static_cast<unsigned>(*r.rating_group));
        EXPECT_DOUBLE_EQ(r.reserved_cost.value_or(0), 0.04131869);
        EXPECT_EQ(r.reserved_cost_currency, "EUR");
        EXPECT_FALSE(r.granted_total_volume.has_value());
        EXPECT_TRUE(r.is_roaming);
        EXPECT_EQ(r.serving_plmn, "999-70");
    }
}

// A row that Doris can never take (a day before its first partition, a name longer than the column)
// goes to the refused file. The others of its batch are stored.
TEST_P(CdrLoading, ABadRowDoesNotCostTheOthers) {
    if (!GetParam()) {
        GTEST_SKIP() << "an INSERT does not say that a row is the reason, so the CHF first tries "
                        "again for about 5 minutes (ADR-0861)";
    }
    {
        chf::CdrWriter writer(options);
        for (int i = 1; i <= 300; ++i) {
            auto r = record(i);
            if (i == 77) {
                r.invocation_time_stamp = 946684800; // 2000-01-01
            }
            if (i == 200) {
                r.charging_data_ref = std::string(65, 'x');
            }
            writer.write(r);
        }
        // Doris answers before it has read all rows, and may close the connection before the CHF
        // has read the answer. The CHF then sends them once more.
        for (int i = 0; i < 10 && releases_in_doris(writer, subscriber) < 298U; ++i) {
            writer.flush();
        }
        EXPECT_EQ(releases_in_doris(writer, subscriber), 298U);
    }
    const auto kept = refused();
    EXPECT_EQ(std::ranges::count(kept, '\n'), 2);
    EXPECT_NE(kept.find("('2000-01-01', "), std::string::npos) << kept;
    EXPECT_EQ(dir.segments(), 0U);
}

// A CHF before ADR-0892 left VALUES tuples in the journal.
TEST_P(CdrLoading, RowsOfAnOlderChfInTheJournalAreStored) {
    {
        chf::CdrJournal older(dir.path());
        for (int i = 1; i <= 5; ++i) {
            older.append(chf::cdr_tuple(chf::cdr_row(record(i))));
        }
    }
    options.flush_interval_ms = 100;
    chf::CdrWriter writer(options);
    for (int i = 0; i < 100 && dir.segments() > 0; ++i) {
        std::this_thread::sleep_for(100ms);
    }
    EXPECT_EQ(releases_in_doris(writer, subscriber), 5U);
}

// Of several backends one does not answer; or none, then the CHF uses INSERT.
TEST_P(CdrLoading, ABackendThatDoesNotAnswerIsPassedOver) {
    options.load_urls.insert(options.load_urls.begin(), "http://127.0.0.1:1");
    chf::CdrWriter writer(options);
    for (int i = 1; i <= 4; ++i) {
        writer.write(record(i));
        writer.flush();
    }
    EXPECT_EQ(releases_in_doris(writer, subscriber), 4U);
}
