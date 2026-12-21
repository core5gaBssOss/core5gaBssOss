#pragma once

// The P-CSCF as the application function of N5: Npcf_PolicyAuthorization of TS 29.514 V19
// (specs/5G_APIs-REL-19/TS29514_Npcf_PolicyAuthorization.yaml), one application session per call
// and UE, towards the PCF that the BSF names (TS29521_Nbsf_Management.yaml, pcfBindings).
//
// The SIP side never waits: requests are done by worker threads, those of one call in order.
//
// DISCLOSED, not built:
//   * No event subscription ("evSubsc"): loss of the bearer comes as a termination request only,
//   and
//     there is no access network charging information or user location.
//   * No priority (MPS, MCS), emergency ("servUrn"), sponsored data or PCF restoration.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace pcscf {

struct Media {
    std::string ue_ipv4;
    std::string charging_id;   // the ICID
    nlohmann::json components; // media_components()
    bool operator==(const Media&) const = default;
};

class MediaPolicy {
public:
    virtual ~MediaPolicy() = default;
    // Asks for the QoS of a call's media, or changes it. Both return at once.
    virtual void update(const std::string& call, Media media) = 0;
    virtual void end(const std::string& call) = 0;
};

struct PolicyConfig {
    std::string bsf_base;
    std::string dnn;           // of the IMS PDU session
    std::string callback_base; // our apiRoot and path; the call's name follows
    std::size_t workers = 4;
    std::size_t max_sessions = 100'000;
    // May a call go on without its own QoS flow when the PCF or BSF does not answer, or does not
    // know the UE's PDU session? A PCF that refuses the media always ends the call.
    bool call_without_qos = true;
    std::chrono::milliseconds retry_after{1000};
};

class PolicyClient : public MediaPolicy {
public:
    struct Loss {
        std::string cause;        // TS 29.514 TerminationCause, or the PCF's refusal
        bool ue_reachable = true; // false: its PDU session is gone
    };
    using Lost = std::function<void(const std::string& call, const Loss&)>;
    using Counted = std::function<void(const char* operation, long status)>; // 0: no answer

    // `lost` is called from any thread, without locks held.
    PolicyClient(PolicyConfig config,
                 sbi_core::http2::TlsConfig tls,
                 Lost lost,
                 Counted counted = {});
    ~PolicyClient() override;
    PolicyClient(const PolicyClient&) = delete;
    PolicyClient& operator=(const PolicyClient&) = delete;

    void update(const std::string& call, Media media) override;
    void end(const std::string& call) override;
    // The PCF asks to end an application session (TS 29.514 4.2.5.3). False: not known here.
    bool terminated(const std::string& call, const std::string& cause);
    std::size_t sessions() const; // at a PCF

private:
    struct Session {
        std::optional<Media> wanted; // newest, not asked for yet
        bool ended = false;
        bool busy = false;   // a worker has it
        bool queued = false; // in queue_
        int failed_deletes = 0;
        std::string url; // of the Individual Application Session Context; empty: none
    };
    struct Result {
        std::string url;
        bool repeat = false; // the request was a deletion and failed
        std::optional<Loss> loss;
    };
    void queue(const std::string& call, Session& session);
    void work(const std::stop_token& stop);
    Result carry_out(sbi_core::http2::Client& client,
                     const std::string& call,
                     std::string url,
                     bool ended,
                     const std::optional<Media>& wanted);
    Result create(sbi_core::http2::Client& client, const std::string& call, const Media& media);
    std::optional<std::string> find_pcf(sbi_core::http2::Client& client, const std::string& ue);
    std::optional<sbi_core::http2::ClientResponse> send(sbi_core::http2::Client& client,
                                                        const char* operation,
                                                        const char* method,
                                                        const std::string& url,
                                                        const nlohmann::json* body = nullptr,
                                                        const char* type = "application/json");
    Result without_qos(const std::string& cause) const;

    PolicyConfig config_;
    sbi_core::http2::TlsConfig tls_;
    Lost lost_;
    Counted counted_;

    mutable std::mutex mutex_;
    std::condition_variable_any ready_;
    std::map<std::string, Session> sessions_;
    std::deque<std::string> queue_;
    std::vector<std::jthread> workers_; // last: they stop first
};

} // namespace pcscf
