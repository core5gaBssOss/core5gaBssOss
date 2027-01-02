// ADR-1104: SCTP over DTLS over UDP as in RFC 8831, both ends of the same library.

#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "data_channel/engine.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using data_channel::Address;
using data_channel::Certificate;
using data_channel::Engine;
using data_channel::Kind;
using data_channel::Message;
using data_channel::State;

// What one end hears.
class Ear {
public:
    Engine::Callbacks callbacks() {
        return {.message =
                    [this](Message message) {
                        const std::lock_guard lock(mutex_);
                        messages_.push_back(std::move(message));
                        news_.notify_all();
                    },
                .state =
                    [this](State state) {
                        const std::lock_guard lock(mutex_);
                        state_ = state;
                        news_.notify_all();
                    }};
    }
    bool is(State state, std::chrono::seconds longest = 10s) {
        std::unique_lock lock(mutex_);
        return news_.wait_for(lock, longest, [&] { return state_ == state; });
    }
    std::vector<Message> hear(std::size_t count, std::chrono::seconds longest = 10s) {
        std::unique_lock lock(mutex_);
        news_.wait_for(lock, longest, [&] { return messages_.size() >= count; });
        return messages_;
    }

private:
    std::mutex mutex_;
    std::condition_variable news_;
    std::vector<Message> messages_;
    State state_ = State::Waiting;
};

class DataChannel : public ::testing::Test {
protected:
    static constexpr const char* kHere = "127.0.0.1";
    Engine::Peer peer(std::uint16_t port, std::uint16_t sctp) const {
        return {
            .at = {kHere, port}, .sctp_port = sctp, .fingerprints = {certificate_.fingerprint()}};
    }
    void start(Engine& engine) {
        first_ = engine.open({kHere, 41001}, 5000, a_.callbacks()).value();
        second_ = engine.open({kHere, 41002}, 5001, b_.callbacks()).value();
    }
    void meet(Engine& engine) {
        start(engine);
        engine.connect(second_, peer(41001, 5000), false);
        engine.connect(first_, peer(41002, 5001), true);
        ASSERT_TRUE(a_.is(State::Up));
        ASSERT_TRUE(b_.is(State::Up));
    }
    Certificate certificate_;
    Ear a_, b_;
    Engine::Id first_ = 0, second_ = 0;
};

TEST_F(DataChannel, CarriesTextAndDataBothWays) {
    EXPECT_TRUE(certificate_.fingerprint().starts_with("SHA-256 "));
    EXPECT_EQ(certificate_.fingerprint().size(), 8U + 32 * 3 - 1);
    Engine engine(certificate_);
    meet(engine);
    engine.set_delivery(first_, 1002, {.ordered = false, .most_retries = 2, .longest_ms = {}});
    const std::string large(200'000, 'x');
    engine.send(first_, {.stream = 0, .kind = 51, .data = "GET / HTTP/1.1\r\n\r\n"});
    engine.send(first_, {.stream = 65534, .kind = 53, .data = std::string("\0\1", 2)});
    engine.send(first_, {.stream = 1000, .kind = 51, .data = ""});
    engine.send(first_, {.stream = 1000, .kind = 53, .data = large});
    engine.send(first_, {.stream = 1002, .kind = 53, .data = "not in order"});
    const auto got = b_.hear(5);
    ASSERT_EQ(got.size(), 5U);
    std::map<std::uint16_t, std::vector<Message>> by;
    for (const auto& one : got) {
        by[one.stream].push_back(one);
    }
    EXPECT_EQ(by[0].at(0).data, "GET / HTTP/1.1\r\n\r\n");
    EXPECT_EQ(by[0].at(0).kind, 51U);
    EXPECT_EQ(by[65534].at(0).data, std::string("\0\1", 2));
    EXPECT_EQ(by[1000].at(0).kind, static_cast<std::uint32_t>(Kind::Text_empty));
    EXPECT_EQ(by[1000].at(0).data, "");
    EXPECT_TRUE(by[1000].at(1).data == large);
    EXPECT_EQ(by[1002].at(0).data, "not in order");
    engine.send(second_, {.stream = 0, .kind = 51, .data = "200"});
    EXPECT_EQ(a_.hear(1).at(0).data, "200");
    EXPECT_GE(engine.octets(first_), large.size());

    engine.close(first_);
    EXPECT_TRUE(b_.is(State::Down)) << "the other end hears of it";
    EXPECT_TRUE(engine.open({kHere, 41001}, 5000, {}).has_value()) << "the port is free again";
}

TEST_F(DataChannel, TakesOnlyTheCertificateOfTheSdp) {
    Engine engine(certificate_);
    start(engine);
    auto wrong = peer(41001, 5000);
    wrong.fingerprints = {Certificate().fingerprint(), "SHA-1 00:11"};
    engine.connect(second_, wrong, false);
    engine.connect(first_, peer(41002, 5001), true);
    EXPECT_TRUE(b_.is(State::Down));
    EXPECT_FALSE(a_.is(State::Up, 1s));
}

TEST_F(DataChannel, EndsWhenNobodyAnswers) {
    Engine engine(
        certificate_,
        {.most_octets = 1000, .most_waiting = 1500, .longest_setup = 1s, .heartbeat = 1s});
    EXPECT_FALSE(engine.open({"10.99.99.99", 1}, 5000, {}).has_value()) << "not our address";
    start(engine);
    EXPECT_FALSE(engine.open({kHere, 41001}, 5000, {}).has_value()) << "taken";
    engine.connect(first_, peer(41009, 5001), true);
    EXPECT_TRUE(a_.is(State::Down));
    EXPECT_THROW(Engine{certificate_}, std::runtime_error) << "one for each process";
}

TEST_F(DataChannel, WhatIsTooLongIsNotSent) {
    Engine engine(certificate_, {.most_octets = 1000, .most_waiting = 1500});
    start(engine);
    engine.send(first_, {.stream = 1000, .kind = 51, .data = std::string(1001, 'x')});
    engine.send(first_, {.stream = 1000, .kind = 51, .data = std::string(900, 'a')});
    engine.send(first_, {.stream = 1000, .kind = 51, .data = std::string(900, 'b')});
    engine.connect(second_, peer(41001, 5000), false);
    engine.connect(first_, peer(41002, 5001), true);
    EXPECT_EQ(b_.hear(1).size(), 1U) << "what waited goes when the other end is there";
    EXPECT_EQ(b_.hear(2, 1s).size(), 1U);
}

// TS 23.228 AC.6: the network in the middle passes packets on and can read none.
TEST_F(DataChannel, GoesThroughARelay) {
    Engine engine(certificate_);
    start(engine);
    const auto near = engine.open_relay({kHere, 41011});
    const auto far = engine.open_relay({kHere, 41012});
    ASSERT_TRUE(near.has_value() && far.has_value());
    EXPECT_FALSE(engine.open_relay({kHere, 41012}).has_value());
    engine.connect_relay(*near, {kHere, 41001});
    engine.connect_relay(*far, {kHere, 41002});
    engine.join_relays(*near, *far);
    engine.connect(second_, peer(41012, 5000), false);
    engine.connect(first_, peer(41011, 5001), true);
    ASSERT_TRUE(a_.is(State::Up));
    engine.send(first_, {.stream = 1000, .kind = 51, .data = "through"});
    EXPECT_EQ(b_.hear(1).at(0).data, "through");
    EXPECT_GT(engine.octets(*near), 7U);
}

} // namespace
