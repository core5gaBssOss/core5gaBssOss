#pragma once

// Open 5G ProSe direct discovery at the 5G DDNMF (TS 24.554 V19.6.0 6.2.2, 6.2.4, 6.2.8), each
// step charged on N48 (ADR-0928).

#include "sbi_core/http2_client.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "app_keys/phone_listener.hpp"
#include "charging.hpp"
#include "codes.hpp"
#include "entries.hpp"
#include "event_charging/event_charging.hpp"
#include "messages.hpp"
#include "mns_core/live.hpp"

namespace ddnmf {

// What the subscriber may do in this network, from the UDM.
struct Permission {
    bool announce = false;
    bool monitor = false;
};
// A ProseSubscriptionData of TS29503_Nudm_SDM.yaml.
Permission permission_of(const nlohmann::json& subscription, const Plmn& home);

class Subscriptions {
public:
    virtual ~Subscriptions() = default;
    // The error: the UDM gave no answer.
    virtual tl::expected<Permission, std::string> of(const std::string& supi) = 0;
};

// Nudm_SDM_Get of prose-data, kept for a while.
class UdmSubscriptions final : public Subscriptions {
public:
    UdmSubscriptions(std::string udm_base,
                     Plmn home,
                     std::chrono::seconds keep,
                     std::chrono::milliseconds timeout,
                     sbi_core::http2::TlsConfig tls);
    tl::expected<Permission, std::string> of(const std::string& supi) override;

private:
    const std::string udm_base_;
    const Plmn home_;
    const std::chrono::seconds keep_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::map<std::string, std::pair<Permission, std::chrono::steady_clock::time_point>> kept_;
};

// One of the `applications` of the configuration: an app on the phone and what it may discover.
struct Application {
    std::string os_id; // 32 hexadecimal digits, small
    std::string os_app_id;
    std::vector<std::string> application_ids; // ProSe application IDs
    bool announce = true;
    bool monitor = true;
};

struct Charge {
    bool enabled = false;
    event_charging::Mode mode = event_charging::Mode::Pec;
    std::int64_t announcing_rating_group = 0; // 0: recorded without a price
    std::int64_t monitoring_rating_group = 0;
    std::int64_t match_report_rating_group = 0;
};

struct Rules {
    Plmn home;
    int mnc_digits = 2;
    std::vector<Application> applications;
    std::int64_t code_minutes = 60;          // T5060, at most what the phone asks for
    std::int64_t filter_minutes = 60;        // T5064
    std::int64_t match_minutes = 60;         // T5072
    std::int64_t refresh_minutes = 10;       // T5074
    int max_offset = 16;                     // seconds, 1 to 32
    std::chrono::seconds oldest_report{300}; // a match that was heard longer ago is not accepted
    Charge charge;
};

class Service {
public:
    // Called with "announce", "monitor", "stop", "metadata", "match" and the result.
    using Counted = std::function<void(const char* operation, const char* result)>;

    Service(Rules rules,
            Secret secret,
            Entries& entries,
            Subscriptions& subscriptions,
            event_charging::Client& charging,
            Counted counted);

    using Reply = app_keys::PhoneListener::Reply;
    // The request of a phone whose identity TLS has shown.
    Reply handle(const std::string& supi, const std::string& document);
    // From the next request on. The network (home, mnc_digits) stays.
    void set(Rules rules) { rules_.set(std::move(rules)); }

private:
    // Nothing to answer now: the UDM or the CHF fails. The phone sends it again.
    struct Unavailable {};
    using Result = tl::expected<Answer, Unavailable>;

    Result discover(const std::string& supi, const DiscoveryRequest& request);
    Result announce(const std::string& supi, const DiscoveryRequest& request);
    Result monitor(const std::string& supi, const DiscoveryRequest& request);
    Result match(const std::string& supi, const MatchReport& report);
    std::optional<Cause> not_allowed(const DiscoveryRequest& request, bool announces) const;
    // The service between the two halves of its charging.
    Result
    charged(const Event& event, std::int64_t transaction, const std::function<Answer()>& service);

    mns::Live<Rules> rules_;
    const Secret secret_;
    const nlohmann::json home_;
    Entries& entries_;
    Subscriptions& subscriptions_;
    event_charging::Client& charging_;
    const Counted counted_;

    // A phone that gets no response sends the same message again (6.2.2.6.1 b): it is answered from
    // here and pays once. One request of a phone at a time.
    struct Given {
        std::string body;
        std::chrono::steady_clock::time_point at;
    };
    struct Lane {
        std::mutex mutex;
        std::map<std::string, Given> given; // by SUPI and a digest of the request
    };
    std::array<Lane, 64> lanes_;
};

} // namespace ddnmf
