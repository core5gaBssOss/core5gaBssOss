#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <unordered_map>

// ADR-0876: what a subscriber may have, from the UDM over N10 (TS 29.503 Nudm_SDM, sm-data), and
// the PDU sessions that must end when it changes (TS 23.502 4.3.2.2.1 step 4, 4.3.4.2 step 1).
namespace smf {

enum class SessionAccess {
    Allowed,
    Barred,        // odbPacketServices ALL_PACKET_SERVICES
    NotSubscribed, // the UDM knows no session subscription
    Unknown,       // the UDM gave no answer
};

// SmSubsData (TS29503_Nudm_SDM.yaml), or one SessionManagementSubscriptionData.
SessionAccess session_access(const nlohmann::json& sm_subs_data);

// ADR-1019, TS 33.501 6.6.1: the user plane security policy of a session as an UpSecurity (TS
// 29.571): that of the subscription for this DNN, else the first of `local` that has the DNN or "*"
// ({"dnn", "integrity", "confidentiality"}); null when neither has one.
nlohmann::json up_security_of(const nlohmann::json& sm_subs_data,
                              const std::string& dnn,
                              const nlohmann::json& local);

// One session: whose, and where.
struct SubscribedSession {
    std::string supi;
    nlohmann::json serving_plmn; // PlmnIdNid, or null
    nlohmann::json snssai;
    std::string dnn;
};

class SessionSubscriptions {
public:
    // Ends session `ref` with this 5GSM cause.
    using End = std::function<void(const std::string& ref, std::uint8_t sm_cause)>;

    // An empty `udm_base` switches all of it off: every session is allowed and none is watched.
    SessionSubscriptions(std::string udm_base,
                         std::string callback_base,
                         const std::string& nrf_base,
                         std::string smf_instance_id,
                         sbi_core::http2::TlsConfig tls);
    ~SessionSubscriptions();
    SessionSubscriptions(const SessionSubscriptions&) = delete;
    SessionSubscriptions& operator=(const SessionSubscriptions&) = delete;

    void start(End end);
    void stop(); // `end` is not called any more

    // `sm_data`: what the UDM answered, when it did.
    SessionAccess check(const SubscribedSession& session, nlohmann::json* sm_data = nullptr);

    // Subscribes to changes for a session that was set up. The subscription is read once more after
    // it, so a change in between is not missed.
    void watch(const std::string& ref, SubscribedSession session);
    // The UDM reported a change: the session ends, with "reactivation requested" when the
    // subscriber may still have it, so that it comes back under the new subscription.
    void changed(const std::string& ref);
    void forget(const std::string& ref); // the session is gone

private:
    struct Watched {
        SubscribedSession session;
        std::string subscription_id; // empty until the UDM has confirmed one
        std::chrono::system_clock::time_point renew_at;
    };

    void subscribe(const std::string& ref);
    void act_on(const std::string& ref, bool replaced);
    void unsubscribe(const std::string& supi, const std::string& subscription_id);
    tl::expected<std::pair<std::string, std::chrono::system_clock::time_point>, std::string>
    request_subscription(const std::string& ref, const SubscribedSession& session);
    tl::expected<sbi_core::http2::ClientResponse, std::string>
    call(const std::string& method, const std::string& url, const nlohmann::json& body = nullptr);

    const std::string udm_base_;
    const std::string callback_base_;
    const std::string smf_instance_id_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
    End end_;
    std::mutex mutex_;
    std::unordered_map<std::string, Watched> watched_;
    boost::asio::thread_pool workers_{8};
    std::jthread renewal_;
};

} // namespace smf
