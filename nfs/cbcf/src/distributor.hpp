#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "warnings.hpp"

namespace cbcf {

// Brings the warnings to all AMFs and hears from them what the gNBs do (N50): TS 23.041 V19.4.0
// 9A.2, with Namf_Communication of TS 29.518 (ADR-0910).
class Distributor {
public:
    struct Settings {
        std::string nrf_base;
        std::string nf_instance_id;
        std::string callback_base; // .../{amf}/areas and .../{amf}/restarts follow
        std::chrono::seconds refresh{60};
        std::chrono::milliseconds retry{2000};
    };
    Distributor(Settings settings, Warnings& warnings, sbi_core::http2::TlsConfig tls);

    void wake(); // there is something to send

    // A NonUeN2InfoNotify of `amf` with its NGAP message. False: it cannot be read.
    bool notified(const std::string& amf,
                  const std::vector<std::uint8_t>& ngap,
                  const nlohmann::json& data);
    bool knows(const std::string& amf);
    nlohmann::json amfs(); // for the operator

private:
    struct Amf {
        std::string root;
        std::set<std::string> instances;        // NF instance IDs at this address
        std::vector<std::string> subscriptions; // their URIs
        bool subscribed = false;
        bool reached = false;
    };
    struct Restarted {
        std::string amf;
        nlohmann::json node;
    };
    void run(const std::stop_token& stop);
    bool discover();
    bool subscribe(const std::string& id, Amf& amf);
    bool bring(const std::string& id, Amf& amf);
    // False: to be tried again.
    bool send(const Amf& amf, const Order& order, const nlohmann::json& node);

    Settings settings_;
    Warnings& warnings_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable_any changed_;
    bool awake_ = true;
    std::map<std::string, Amf> amfs_; // by an ID of ours; changed by the thread only
    std::deque<Restarted> restarted_;
    std::jthread thread_; // last: ends before what it uses
};

} // namespace cbcf
