#pragma once

// ADR-0856: phones that send SMS to each other, and the AMF they are on, towards a real SMSF
// (TS 23.502 4.13.3): Nsmsf_SMService_Activate and UplinkSMS out, N1N2MessageTransfer and
// EnableUEReachability in. The SMSF's `amf_base_url` must point here. A phone acknowledges every
// SMS it receives.
//
// Not a full AMF: it does not check the SMSF's token, and it registers at the NRF as an AF, so no
// other NF discovers it as an AMF.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "sms_core/sms.hpp"

namespace service_traffic {

struct SmsConfig {
    std::string nrf_base;
    std::string smsf_base;
    std::string listen_address;
    std::uint16_t listen_port = 0;
    std::string nf_instance_id; // of the AF at the NRF
    std::string amf_id;         // of the AMF in the UE SMS contexts
    sbi_core::http2::TlsConfig tls;
    std::uint64_t first_imsi = 0; // the subscriber with first_msisdn
    std::uint64_t first_msisdn = 0;
    std::string service_centre; // digits, without +
    std::chrono::milliseconds answer_within{30000};
    std::uint32_t phone_workers = 4;
    std::chrono::seconds heartbeat{15}; // the NRF expects one in twice this time
};
SmsConfig sms_config_of(const nlohmann::json& section);

class SmsPhones {
public:
    enum class Result { Accepted, Refused, Failed };

    explicit SmsPhones(SmsConfig config);
    ~SmsPhones();
    SmsPhones(const SmsPhones&) = delete;
    SmsPhones& operator=(const SmsPhones&) = delete;

    // Activates SMS for one phone, again until it works or `limit` is over: the NRF gives no token
    // for the SMSF before both are registered.
    bool wait_ready(const std::string& imsi, std::chrono::milliseconds limit);

    // One SMS from phone to phone (IMSI digits), until the service centre has taken or refused it.
    // The delivery to the other phone comes later.
    Result send(const std::string& from, const std::string& to);

    std::uint64_t delivered() const { return delivered_; }
    std::uint16_t port() const { return server_.local_port(); }

private:
    struct Submission {
        std::optional<sms_core::RpMessage> reply;
    };
    struct Arrived {
        std::string supi;
        sms_core::CpMessage cp;
        sms_core::RpMessage rp;
    };
    std::string msisdn_of(const std::string& imsi) const;
    bool activate(const std::string& imsi);
    bool uplink(const std::string& supi, const sms_core::Bytes& payload);
    sbi_core::http2::Response downlink(const sbi_core::http2::Request& request);
    void answer_arrivals(const std::stop_token& stop);

    SmsConfig config_;
    sbi_core::http2::Client nrf_client_;
    sbi_core::TokenSource tokens_;
    sbi_core::http2::Client client_;

    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::unordered_set<std::string> active_;    // SUPIs with a UE SMS context
    std::map<std::string, Submission> sending_; // by the sender's SUPI: one SMS at a time each
    std::deque<Arrived> arrived_;
    std::atomic<std::uint64_t> delivered_{0};

    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    sbi_core::http2::Server server_;
    std::vector<std::thread> server_threads_;
    std::vector<std::jthread> phones_;
    std::jthread heartbeats_;
};

} // namespace service_traffic
