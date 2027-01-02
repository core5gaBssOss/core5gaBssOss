#pragma once

// The message gateways of TS 23.554 V19.8.0 5.3.4: they turn a message of the MSGin5G service into
// an SMS, into a request to the platform of other devices, or into a cell broadcast, and back.

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>

#include "ue_tracking/mailbox.hpp"
#include "ue_tracking/resources.hpp"

namespace msggw {

using Clock = std::chrono::system_clock;
using ue_tracking::Refusal;

struct Platform { // of devices that are not phones, by their domain
    std::string url;
    std::string caller;   // who may send for them: a name in a certificate
    bool reports = false; // it tells later whether the device has the message
};

struct Settings {
    std::string sms_domain;                     // phones are <number>@<sms_domain>
    std::map<std::string, std::string> numbers; // application -> its number for SMS
    std::map<std::string, Platform> platforms;
    std::map<std::string, nlohmann::json> areas; // Broadcast Area ID -> `broadcast_areas` entry
};
// The settings `sms_domain`, `application_numbers`, `device_platforms`, `broadcast_areas`.
tl::expected<Settings, std::string> parse_settings(const nlohmann::json& config);

struct Answer {
    int status = 0;
    nlohmann::json body;
};
// Nothing: no answer. `body` null: a GET.
using Ask =
    std::function<std::optional<Answer>(const std::string& url, const nlohmann::json& body)>;

struct Peers {
    std::string server_base;    // the MSGin5G server
    std::string smsc_base;      // SMS centre
    std::string broadcast_base; // CBCF
    std::function<std::optional<Answer>(const std::string& url, const nlohmann::json& body)> ask;
};

using Done = tl::expected<void, Refusal>;

// Messages from the MSGin5G server. `body`: L3gMessageDelivery, N3gMessageDelivery and
// BgMessageDelivery of TS 29.538. The ID of the SMS is for Reports.
tl::expected<std::string, Refusal>
send_sms(const Settings& settings, const Peers& peers, const nlohmann::json& body);
Done send_to_device(const Settings& settings, const Peers& peers, const nlohmann::json& body);
Done send_broadcast(const Settings& settings,
                    const Peers& peers,
                    const nlohmann::json& body,
                    Clock::time_point now);
// A DeliveryStatusReport for a device.
Done report_to_device(const Settings& settings, const Peers& peers, const nlohmann::json& body);

// Messages to the MSGin5G server. An SMS of a phone to the number of an application: {"from":
// GPSI, "number", "text"}.
Done sms_from_phone(const Settings& settings, const Peers& peers, const nlohmann::json& sms);
// {"from", "to", "to_type", "id", "payload", "report", "keep"}
Done message_from_device(const Settings& settings,
                         const Peers& peers,
                         const std::function<bool(const std::string&)>& caller_is,
                         const nlohmann::json& message);
// {"from", "to", "to_type", "id", "delivered", "why"}
Done report_from_device(const Settings& settings,
                        const Peers& peers,
                        const std::function<bool(const std::string&)>& caller_is,
                        const nlohmann::json& report);

// DeliveryStatusReport about `message` (23.554 8.6.1 step 4a).
nlohmann::json report_on(const nlohmann::json& message, const std::string& why_not);

// Reports that are still to come or to send: of an SMS the SMS centre is asked until it knows.
// Kept in `state`, so that a restart loses none.
class Reports {
public:
    Reports(nf_config::StateMap& state,
            std::size_t most,
            std::chrono::seconds every,
            std::chrono::seconds longest,
            Peers peers);

    // False: too many wait, so there will be no report.
    bool expect_sms(const std::string& sms_id, const nlohmann::json& message);
    bool send(const nlohmann::json& report);

private:
    bool add(nlohmann::json entry);
    void run(const std::stop_token& stop);
    bool settle(nlohmann::json& entry) const; // true: over
    bool deliver(const nlohmann::json& report) const;

    ue_tracking::Resources all_;
    const std::chrono::seconds every_;
    const std::chrono::seconds longest_;
    const Peers peers_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    bool news_ = true;
    std::jthread worker_; // last: it uses the others
};

} // namespace msggw
