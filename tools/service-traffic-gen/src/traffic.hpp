#pragma once

// ADR-0856: charged calls of the older and the IMS services, at a fixed rate, against a real CHF:
//   * "ro"  -- VoNR and VoLTE: an IMS call over Diameter Ro (TS 32.260 5.3.2.2, SCUR), told apart
//   by
//              rating group and Access-Network-Information (TS 32.299 7.2.1);
//   * "cap" -- 2G and 3G: a CAMEL call over CAP (TS 29.078), told apart by the service key;
//   * "sms" -- an SMS from phone to phone through a real SMSF and SMSC (sms_phones.hpp).
//
// A call's length is reported, not waited for: a 90 s call takes as long as its messages. No SIP,
// no radio and no voice packets are involved.

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "sms_phones.hpp"

namespace service_traffic {

struct Service {
    std::string name;
    std::string protocol;           // "ro" or "cap"
    double share = 1.0;             // of the calls, relative to the other services
    std::uint32_t rating_group = 0; // "cap": the service key
    std::string access_network;     // "ro" only
    std::uint64_t first_imsi = 0;
    std::uint32_t subscribers = 1;
    double mean_seconds = 90;
    std::uint32_t max_seconds = 1800;
};

struct Config {
    std::string chf_host = "127.0.0.1";
    std::uint16_t diameter_port = 3868;
    std::uint16_t cap_port = 2905;
    std::uint32_t ro_connections = 4;
    std::string origin_realm;
    std::string destination_realm;
    std::uint32_t requested_seconds = 300;
    std::chrono::milliseconds answer_within{5000};
    double calls_per_second = 1;
    std::uint32_t workers = 8;
    std::uint64_t seed = 1;
    std::uint64_t max_calls = 0; // 0: until stopped
    std::vector<Service> services;
    std::optional<SmsConfig> sms;
    std::chrono::seconds delivery_wait{0}; // for the last SMS, after the last call
};
// Throws std::exception for a setting that is missing or makes no sense.
Config config_of(const nlohmann::json& file);

// Which call comes n-th: the same for the same seed, on any worker.
struct Call {
    std::size_t service = 0;
    std::string imsi;
    std::uint32_t seconds = 0;
    std::string other_imsi; // "sms": the recipient
};
Call call_of(const Config& config, std::uint64_t n);

struct Counters {
    std::atomic<std::uint64_t> attempted{0};
    std::atomic<std::uint64_t> completed{0};
    std::atomic<std::uint64_t> refused{0};   // the CHF gave no time at the start
    std::atomic<std::uint64_t> cut_short{0}; // no more time during the call
    std::atomic<std::uint64_t> failed{0};    // no usable answer
    std::atomic<std::uint64_t> seconds{0};   // reported as used by completed calls
    std::atomic<std::uint64_t> renewals{0};
};

class Generator {
public:
    explicit Generator(Config config);
    ~Generator();
    Generator(const Generator&) = delete;
    Generator& operator=(const Generator&) = delete;

    // Runs until `stop`, or until max_calls are done. Every started call is finished.
    void run(const std::atomic<bool>& stop);
    std::uint16_t sms_port() const { return sms_ ? sms_->port() : 0; }
    nlohmann::json report() const;

private:
    class Worker;
    Config config_;
    std::vector<std::unique_ptr<Counters>> counters_; // by service
    std::atomic<std::uint64_t> next_{0};
    std::atomic<std::uint64_t> late_{0}; // started over 1 s after their time
    std::string run_id_;
    std::unique_ptr<SmsPhones> sms_;
};

} // namespace service_traffic
