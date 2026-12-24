#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

#include "nf_config/redis_router.hpp"

// TS 29.500 5.2.8 "Detection of duplicated request message" (ADR-0352, ADR-0880). Optional for
// both sides. With an idempotency key the server "may use the idempotency key to determine if it
// is a duplicated request message; and if so produce a proper response based on the current state
// of the resource/session context considering the original request has been processed."
//
// A request claims its key before anything is done for it. The claim is short and is renewed for as
// long as the request is being worked on, so three cases can be told apart when the key comes
// again: answered (the same answer is given), still being worked on (the client has to ask again
// later: doing it twice would reserve money twice), and ended without an answer or with its CHF
// (done now, as if it were the first).
namespace chf {

struct IdempotentResponse {
    int status = 0;
    std::string location;
    std::string content_type;
    std::string body;
};

class RepeatedRequests {
public:
    struct Settings {
        std::chrono::seconds remember{3600}; // how long an answer is kept; 0: no detection
        std::chrono::milliseconds poll{20};
        std::chrono::milliseconds wait{2000}; // a repeat waits this long for the first one's answer
        std::chrono::milliseconds claim{10000}; // without a sign of life the claim ends
    };
    RepeatedRequests(nf_config::RedisRouter redis, Settings settings);
    ~RepeatedRequests();
    RepeatedRequests(const RepeatedRequests&) = delete;
    RepeatedRequests& operator=(const RepeatedRequests&) = delete;

    // The right to do one request. It ends with the object; without answered() a repeat is done.
    class Claim {
    public:
        Claim(RepeatedRequests& owner, std::string key, std::string mark);
        ~Claim();
        Claim(const Claim&) = delete;
        Claim& operator=(const Claim&) = delete;
        void answered(const IdempotentResponse& response);

    private:
        RepeatedRequests* owner_;
        std::string key_;
        std::string mark_;
        bool open_ = true;
    };

    // One of the three cases. Neither an answer nor a claim: the first one is still worked on.
    struct Arrival {
        std::unique_ptr<Claim> claim;
        std::optional<IdempotentResponse> answer;
    };
    Arrival arrive(const std::string& key);

    bool enabled() const { return settings_.remember.count() > 0; }

private:
    void renew();
    void forget(const std::string& key);

    nf_config::RedisRouter redis_;
    Settings settings_;
    std::mutex mutex_;
    std::condition_variable stop_;
    bool stopping_ = false;
    std::set<std::string> working_; // Redis keys of the open claims of this process
    std::jthread renewer_;
};

} // namespace chf
