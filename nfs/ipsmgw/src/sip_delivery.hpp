#pragma once

// An SMS to a phone in a SIP MESSAGE, and the phone's report in another one (TS 24.341 V19.0.0
// 5.3.3.4.1, 5.3.3.4.2). deliver() waits for the report; request() and response() come from the SIP
// endpoint's thread.

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

#include "sms_core/sms.hpp"
#include "users.hpp"

namespace ipsmgw {

enum class SipFailure {
    NotSent,  // the IMS or the phone refused the MESSAGE: it does not have the SMS
    NoReport, // the phone may have it, but sent no report in time
    Busy,     // too many SMS wait here
};

class SipDelivery {
public:
    struct Settings {
        std::string own_uri; // the SIP URI of this IP-SM-GW
        std::chrono::milliseconds report_time{40'000};
        std::size_t most = 1000;
    };
    using Send = std::function<void(std::unique_ptr<resip::SipMessage>)>;
    SipDelivery(Settings settings, Send send)
        : settings_(std::move(settings)), send_(std::move(send)) {}

    // The phone's RP-ACK or RP-ERROR to this RP-DATA.
    tl::expected<sms_core::RpMessage, SipFailure> deliver(const User& user,
                                                          const sms_core::RpMessage& sms);

    void request(const resip::SipMessage& message); // a MESSAGE; always answered
    void response(const resip::SipMessage& message);

private:
    struct Waiting {
        std::vector<std::string> impus;
        std::uint8_t reference = 0; // RP-MR
        std::optional<sms_core::RpMessage> report;
        bool refused = false;
    };
    Settings settings_;
    Send send_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::string, Waiting> waiting_; // by Call-ID
};

} // namespace ipsmgw
