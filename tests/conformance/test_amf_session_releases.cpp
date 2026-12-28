// ADR-0962: a PDU session release that the SMF did not answer is sent again.
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <vector>

#include "../../nfs/amf/src/session_releases.hpp"

#include <gtest/gtest.h>

using amf::SessionReleases;
using Answer = SessionReleases::Answer;
using namespace std::chrono_literals;

namespace {

class Saved final : public nf_config::StateMap {
public:
    void put(const std::string& key, const std::string& value) override {
        const std::lock_guard lock(mutex_);
        entries_[key] = value;
    }
    void remove(const std::string& key) override {
        const std::lock_guard lock(mutex_);
        entries_.erase(key);
    }
    std::vector<std::pair<std::string, std::string>> load() override {
        const std::lock_guard lock(mutex_);
        return {entries_.begin(), entries_.end()};
    }

private:
    std::mutex mutex_;
    std::map<std::string, std::string> entries_;
};

class Smf {
public:
    std::atomic<bool> up = false;
    SessionReleases::Send send() {
        return [this](const std::string& uri, bool i_smf_only) {
            const std::lock_guard lock(mutex_);
            asked_.emplace_back(uri, i_smf_only);
            return up ? Answer::Released : Answer::None;
        };
    }
    std::vector<std::pair<std::string, bool>> asked() {
        const std::lock_guard lock(mutex_);
        return asked_;
    }

private:
    std::mutex mutex_;
    std::vector<std::pair<std::string, bool>> asked_;
};

bool within(std::chrono::milliseconds time, const std::function<bool()>& what) {
    const auto until = std::chrono::steady_clock::now() + time;
    while (!what()) {
        if (std::chrono::steady_clock::now() > until) {
            return false;
        }
        std::this_thread::sleep_for(5ms);
    }
    return true;
}

const std::string kOne = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/smctx-1";
const std::string kTwo = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/smctx-2";
constexpr SessionReleases::Pauses kShort{.first = 20ms, .longest = 40ms, .give_up = 60s};

} // namespace

TEST(AmfSessionReleases, OneThatWasAnsweredIsNotSentAgain) {
    Smf smf;
    Saved saved;
    SessionReleases releases(smf.send(), &saved, kShort);
    releases.begin(kOne, false);
    EXPECT_EQ(saved.load().size(), 1U) << "an AMF that dies now would forget it";
    releases.end(kOne, Answer::Released);
    std::this_thread::sleep_for(100ms);
    EXPECT_TRUE(smf.asked().empty());
    EXPECT_EQ(releases.open(), 0U);
    EXPECT_TRUE(saved.load().empty());
}

TEST(AmfSessionReleases, OneWithoutAnAnswerIsSentUntilThereIsOne) {
    Smf smf;
    Saved saved;
    SessionReleases releases(smf.send(), &saved, kShort);
    releases.begin(kOne, true);
    releases.end(kOne, Answer::None);
    ASSERT_TRUE(within(5s, [&] { return smf.asked().size() >= 3; }));
    EXPECT_EQ(releases.open(), 1U);
    smf.up = true;
    ASSERT_TRUE(within(5s, [&] { return releases.open() == 0; }));
    EXPECT_TRUE(saved.load().empty());
    for (const auto& [uri, i_smf_only] : smf.asked()) {
        EXPECT_EQ(uri, kOne);
        EXPECT_TRUE(i_smf_only);
    }
}

TEST(AmfSessionReleases, ARestartedAmfGoesOn) {
    Smf smf;
    Saved saved;
    {
        SessionReleases releases(smf.send(), &saved, {.first = 1h, .longest = 1h, .give_up = 24h});
        releases.begin(kOne, false);
        releases.begin(kTwo, false); // its first try never ends
        releases.end(kOne, Answer::Refused);
    }
    smf.up = true;
    SessionReleases releases(smf.send(), &saved, kShort);
    ASSERT_TRUE(within(5s, [&] { return releases.open() == 0; }));
    EXPECT_EQ(smf.asked().size(), 2U);
}

// A phone's sessions are released one after the other. An AMF that is killed while the SMF does not
// answer the first one still releases the second.
TEST(AmfSessionReleases, AllOfAPhoneAreNotedBeforeTheFirstIsSent) {
    Smf smf;
    Saved saved;
    {
        SessionReleases releases(smf.send(), &saved, {.first = 1h, .longest = 1h, .give_up = 24h});
        releases.begin({kOne, kTwo});
        const auto noted = saved.load();
        EXPECT_EQ(noted.size(), 2U);
        releases.begin(kOne, false); // its turn
        EXPECT_EQ(saved.load(), noted);
    }
    smf.up = true;
    SessionReleases releases(smf.send(), &saved, kShort);
    ASSERT_TRUE(within(5s, [&] { return releases.open() == 0; }));
    EXPECT_EQ(smf.asked().size(), 2U);
}

TEST(AmfSessionReleases, OneDeadSmfDoesNotHoldUpTheOthers) {
    std::atomic<int> at_dead = 0;
    std::atomic<int> at_other = 0;
    SessionReleases releases(
        [&](const std::string& uri, bool) {
            if (uri.starts_with("https://dead")) {
                ++at_dead;
                return Answer::None;
            }
            ++at_other;
            return Answer::Released;
        },
        nullptr,
        {.first = 300ms, .longest = 300ms, .give_up = 60s});
    for (int i = 0; i < 50; ++i) {
        const auto uri = "https://dead:1/sm-contexts/" + std::to_string(i);
        releases.begin(uri, false);
        releases.end(uri, Answer::None);
    }
    releases.begin("https://other:1/sm-contexts/1", false);
    releases.end("https://other:1/sm-contexts/1", Answer::None);
    ASSERT_TRUE(within(5s, [&] { return at_other == 1; }));
    EXPECT_LE(at_dead, 5) << "each of them costs a timeout";
}

TEST(AmfSessionReleases, OneThatIsNeverAnsweredIsGivenUp) {
    Smf smf;
    Saved saved;
    SessionReleases releases(smf.send(), &saved, {.first = 50ms, .longest = 50ms, .give_up = 1s});
    releases.begin(kOne, false);
    releases.end(kOne, Answer::None);
    ASSERT_TRUE(within(5s, [&] { return releases.open() == 0; }));
    EXPECT_TRUE(saved.load().empty());
}
