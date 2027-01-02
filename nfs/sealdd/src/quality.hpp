#pragma once

#include <nlohmann/json.hpp>

#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "connections.hpp"
#include "messages.hpp"
#include "relay.hpp"
#include "services.hpp"
#include "ue_tracking/mailbox.hpp"

namespace sealdd {

// How good the delivery is: SDD_TransmissionQualityMeasurement, TS 29.548 6.4
// (TS29548_SDD_TransmissionQualityMeasurement.yaml). The bit rate is measured here, in the relay.
// Latency, jitter and loss are what the phone says, since no standard has a header by which the two
// sides could measure them together.
class Quality {
public:
    struct Settings {
        std::size_t samples = 30;  // of the bit rate that one report is about
        std::size_t history = 100; // reports of one connection that are kept
        std::chrono::seconds history_every{60};
        std::chrono::hours history_lives{24};
    };
    // Asks a phone to measure (TS 24.543 7.2.14.2).
    using Ask = std::function<void(const Connection&, const std::string& measurement)>;

    Quality(Settings settings, nf_config::StateMap& history, const Relay& relay, Ask ask);

    // `content` is a TransQualMeasSubsc.
    std::optional<Refusal> check(const Services& services,
                                 const std::string& caller,
                                 const nlohmann::json& content,
                                 const std::vector<Connection>& connections) const;
    void said(const std::string& gpsi, const std::vector<Measured>& measured);
    // Every so often: measures, tells the subscribers of `mailbox`, and names the connections
    // whose guaranteed quality is missed.
    std::vector<std::string>
    look(const std::vector<Connection>& connections,
         const std::function<std::vector<nlohmann::json>(const Connection&)>& guarantees,
         ue_tracking::Mailbox& mailbox,
         Clock::time_point now);

    // How much of the bandwidth of its application server is in use, in percent; nothing: it has no
    // limit.
    std::optional<int> load(const Connection& one, const std::vector<Connection>& all) const;

    // Of the past, HistTransQualMeasReports. Empty `users`: all. `by_user`: VAL user IDs.
    nlohmann::json reports(const std::vector<std::string>& services,
                           const std::set<std::string>& users,
                           bool by_user) const;

private:
    struct Rate {
        double up = 0, down = 0; // bit/s
    };
    struct Seen {
        Relay::Count count;
        Clock::time_point at;
        std::deque<Rate> rates;
        nlohmann::json said = nlohmann::json::object(); // TransQualMeasData of the phone
        std::set<std::string> asked;
        Clock::time_point kept_at;
        nlohmann::json data = nlohmann::json::object(); // TransQualMeasData, all that is known
    };
    nlohmann::json report(const nlohmann::json& request,
                          const std::vector<const Connection*>& about,
                          bool together,
                          bool by_user,
                          Clock::time_point now) const;

    const Settings settings_;
    nf_config::StateMap& history_state_;
    const Relay& relay_;
    const Ask ask_;
    mutable std::mutex mutex_;
    std::map<std::string, Seen> seen_; // by connection
    std::map<std::string, nlohmann::json> history_;
    std::map<std::string, Clock::time_point> told_; // by subscription and request
    std::map<std::string, bool> over_;              // and criterion and connection
};

// A bit rate of TS 29.571 ("12.5 Mbps") in bit/s. Nothing: it is none.
std::optional<double> read_rate(const nlohmann::json& value);
std::string write_rate(double bits);

// The one value of a TransQualMeasCriteria: its name there and in TransQualMeasData.
std::optional<std::pair<std::string, double>> one_value(const nlohmann::json& criteria);

} // namespace sealdd
