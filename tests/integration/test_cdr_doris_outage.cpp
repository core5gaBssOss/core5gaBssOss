// ADR-0829: CDRs written while Doris is away are kept and stored once it is back. The CHF's real
// CdrWriter against a real Doris, through a relay this test cuts and restores -- what a Doris
// restart looks like to its client.

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "cdr.hpp"

#include <gtest/gtest.h>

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
void write_through_an_outage(int batch_size, int buffer_rows, std::size_t expected) {
    const auto direct = doris_options();
    chf::CdrWriter reader(direct);
    if (!reader.is_connected()) {
        GTEST_SKIP() << "no Doris reachable; CI has one";
    }
    Relay relay(direct.host, std::to_string(direct.port));
    auto options = direct;
    options.host = "127.0.0.1";
    options.port = relay.port();
    options.batch_size = batch_size;
    options.flush_interval_ms = 200;
    options.outage_buffer_rows = buffer_rows;
    chf::CdrWriter writer(options);
    ASSERT_TRUE(writer.is_connected());

    const auto subscriber = "outage-" + std::to_string(::getpid()) + "-" +
                            std::to_string(batch_size) + "-" + std::to_string(buffer_rows);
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
    const auto start = std::chrono::steady_clock::now();
    write_ten();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 3s) << "writers wait for Doris";
    std::this_thread::sleep_for(1500ms); // at least one retry against the closed port
    EXPECT_EQ(stored(), 10u);
    EXPECT_TRUE(writer.detect_gaps(subscriber).empty()) << "held CDRs reported as missing";

    relay.restore();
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
