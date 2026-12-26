#pragma once

// ADR-0920: the subscriptions of Nimsas_ImsEE and what they are told. TS 29.175 V19.7.0 5.5, 6.4
// with TS29175_Nimsas_ImsEE.yaml; ImsReportingOptions, ImsEventFilter and ImsEventReport of TS
// 29.571 V19.8.0 5.11.4; TS 23.228 V19.8.0 AD.2.5 (specs/5G_APIs-REL-19).
//
//   * One notification URI and correlation ID have one subscription: the same pair again replaces
//     it and keeps the count of its reports. The HSS relies on it (nfs/hss/src/ims_events.hpp).
//   * reportMode PERIODIC: what was detected in a period goes out together at its end.
//   * maxNumOfReports, oneTimeNotification, oneTimeReport and expiry end a subscription. One that
//     has made its reports is kept, without a voice, until it expires: the HSS may hand it over
//     again when the user registers, and learns from an expiry that has passed that it is over.
//   * A consumer that answers 404 has forgotten it: the subscription ends.
//
// DISCLOSED: in memory; a subscription for any UE counts its reports over all of them. Events
// other than the four below are refused, and so is a filter this cannot decide: transparent
// information, and an application's PLMN or endpoints.

#include "sbi_core/store_quota.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace imsas {

// The ImsEvent values an SDP shows. ADC_IWK_ESTABLISHMENT needs a media function.
inline const std::set<std::string>& supported_events() {
    static const std::set<std::string> kEvents{
        "ADC_ESTABLISHMENT", "ADC_RELEASE", "BDC_ESTABLISHMENT", "BDC_RELEASE"};
    return kEvents;
}

struct Happening {
    std::string event;
    std::string user; // the served one
    std::string calling;
    std::string called;
    std::string session;
    std::set<std::string> applications;
};

struct Refusal {
    int status = 400;
    std::string cause;
    std::string detail;
    std::string pointer; // the IE, for MANDATORY_IE_INCORRECT and the like
};

class Events {
public:
    using Clock = std::chrono::system_clock;
    using Now = std::function<Clock::time_point()>;
    // To {notificationURI}, for the subscription of this ID.
    using Notify = std::function<void(
        const std::string& id, const std::string& url, const nlohmann::json& body)>;
    // What is established now, as if it happened now; for one user, or of all.
    using Status = std::function<std::vector<Happening>(const std::optional<std::string>& user)>;

    struct Settings {
        sbi_core::StoreLimits limits;
        std::chrono::seconds max_lifetime{86400};
    };
    struct Accepted {
        std::string id;
        nlohmann::json subscription; // ImsEventsSubscription
        nlohmann::json reports;      // array of ImsEventReport, may be empty
    };

    Events(Settings settings, Notify notify, Status status, Now now = Clock::now)
        : settings_(settings), quota_(settings.limits), notify_(std::move(notify)),
          status_(std::move(status)), now_(std::move(now)) {}

    // `body` has been read as an ImsEventsSubscription.
    tl::expected<Accepted, Refusal> create(const std::string& consumer, nlohmann::json body);
    tl::expected<Accepted, Refusal> replace(const std::string& id, nlohmann::json body);
    std::optional<nlohmann::json> get(const std::string& id);
    bool remove(const std::string& id);

    void happened(const Happening& what);
    void tick(); // periodic reports and expiry; about once a second
    std::size_t size() const;

private:
    struct Subscription {
        nlohmann::json body;
        Clock::time_point expires_at;
        std::int64_t allowed = -1; // reports; below 0: no limit
        std::int64_t made = 0;
        std::chrono::seconds period{0}; // 0: on detection
        Clock::time_point next_report;
        nlohmann::json waiting = nlohmann::json::array(); // EventNotification
    };
    tl::expected<Subscription, Refusal> read(nlohmann::json body) const;
    nlohmann::json current(const nlohmann::json& body) const;
    void deliver(const std::string& id, Subscription& s, nlohmann::json notifications);
    Accepted accepted(const std::string& id, Subscription& s);
    void put(const std::string& id, Subscription s);
    void detach(const std::string& id); // its place in the store stays taken
    void erase(const std::string& id);

    Settings settings_;
    sbi_core::StoreQuota quota_;
    Notify notify_;
    Status status_;
    Now now_;
    mutable std::mutex mutex_;
    std::map<std::string, Subscription> by_id_;
    std::map<std::pair<std::string, std::string>, std::string> id_of_; // URI, correlation ID
    std::map<std::string, std::set<std::string>> ids_of_user_;         // "" is any UE
};

} // namespace imsas
