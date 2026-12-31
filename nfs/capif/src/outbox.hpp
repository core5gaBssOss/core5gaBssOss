#pragma once

#include "sbi_core/http2_client.hpp"

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// ADR-0993. What the CCF sends by itself: event notifications (TS 29.222 5.4.2.4), the notice of a
// revoked authorization to the API invoker (5.6.2.5) and to the AEF (AEF_Security_API, 9.1). One
// thread sends in order; a request handler never waits for a receiver.
namespace capif {

class Outbox {
public:
    // Work runs on the outbox's thread and may call send(). At most `limit` pieces wait: more are
    // refused, so a receiver that does not answer cannot fill the memory (REVIEW-5ae0ef1 SUS-02).
    using Work = std::function<void(Outbox&)>;
    Outbox(std::string name, sbi_core::http2::TlsConfig tls, std::size_t limit);
    ~Outbox();
    Outbox(const Outbox&) = delete;
    Outbox& operator=(const Outbox&) = delete;

    void add(Work work);
    // Ends the thread; what waits is not sent any more.
    void stop();
    // POSTs `body` as JSON, twice at most. true for a 2xx answer.
    bool send(const std::string& url, const std::string& body);

private:
    void run(const std::stop_token& stop);

    std::string name_;
    sbi_core::http2::Client client_;
    std::size_t limit_;
    std::mutex mutex_;
    std::condition_variable_any more_;
    std::deque<Work> waiting_;
    std::jthread thread_; // last: it uses all of the above
};

} // namespace capif
