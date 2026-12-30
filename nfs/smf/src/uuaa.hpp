#pragma once

#include "sbi_core/http2_server.hpp"

#include <boost/asio/thread_pool.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <unordered_map>
#include <vector>

#include "uas_core/service_level_aa.hpp"
#include "uas_core/uav_authentication.hpp"

// UUAA-SM: a drone is authenticated by its USS when it sets up a PDU session for UAS services (TS
// 23.256 V19.5.0 5.2.3.2), and again when the USS wants it (5.2.4.1).
namespace smf {

using Bytes = std::vector<std::uint8_t>;

// The `uas` setting.
struct UuaaSettings {
    bool enabled = false;
    struct Service { // a DNN for UAS services, on one slice or, when null, on any
        std::string dnn;
        nlohmann::json snssai;
    };
    std::vector<Service> services;
    std::chrono::milliseconds timeout{10000}; // of the NEF, which waits for the USS
    std::chrono::milliseconds t3594{15000};   // TS 24.501 table 10.3.2
};
tl::expected<UuaaSettings, std::string> parse_uuaa(const nlohmann::json& setting);
bool is_aerial_service(const UuaaSettings& settings,
                       const std::string& dnn,
                       const nlohmann::json& snssai);

// The Service-level-AA container in the 5GSM messages (TS 24.501 V19.8.0 8.3). nullopt: another
// message, or none in it.
std::optional<Bytes> service_level_aa_of_request(const Bytes& establishment_request);
std::optional<Bytes> service_level_aa_of_modification(const Bytes& modification_request);
std::optional<Bytes> service_level_aa_of_complete(const Bytes& authentication_complete);
Bytes service_level_authentication_command(std::uint8_t pdu_session_id, const Bytes& contents);
// A PDU SESSION MODIFICATION COMMAND that changes nothing.
Bytes service_level_aa_modification(std::uint8_t pdu_session_id,
                                    std::uint8_t pti,
                                    const Bytes& contents);
Bytes modification_reject(std::uint8_t pdu_session_id, std::uint8_t pti, std::uint8_t cause);
void append_service_level_aa(Bytes& message, const Bytes& contents); // as optional IE

// What the UE hears of the end of it. SLAR and C2AR are each there when they were asked for.
uas::ServiceLevelAa result_for_ue(const uas::UavLoginStep& result, bool only_c2);

class SessionUuaa {
public:
    struct Session {
        std::string ref; // smContextRef
        std::uint8_t pdu_session_id = 0;
        uas::UavLogin login;
        bool again = false;                              // it is set up already
        bool only_c2 = false;                            // TS 23.256 5.2.5.2.3
        std::optional<std::uint8_t> modification_pti;    // 5.2.5.2.2, of the UE's request
        std::optional<sbi_core::http2::Request> request; // for the session, that goes on with it
    };
    // To the UE. False: it cannot be reached.
    using Send = std::function<bool(const std::string& ref, const Bytes& message)>;
    // The end of it, on a thread of its own.
    using Ended = std::function<void(const Session& session, const uas::UavLoginStep& result)>;

    SessionUuaa(std::unique_ptr<uas::UavAuthentication> nef,
                std::chrono::milliseconds t3594,
                Send send,
                Ended ended);
    ~SessionUuaa();
    SessionUuaa(const SessionUuaa&) = delete;
    SessionUuaa& operator=(const SessionUuaa&) = delete;

    void ask_uss(Session session, std::vector<uas::AaPayload> payloads);
    void ask_ue(Session session, std::vector<uas::AaPayload> payloads);
    // A SERVICE-LEVEL AUTHENTICATION COMPLETE. False: nothing waits for it.
    bool answered(const std::string& ref, const Bytes& contents);
    void forget(const std::string& ref);
    bool busy_with(const std::string& ref);

private:
    struct Run {
        Session session;
        Bytes message; // that the UE has to answer; empty while the USS is asked
        int sent = 0;
        std::uint64_t step = 0;
    };
    using RunPtr = std::shared_ptr<Run>;

    bool current(const RunPtr& run, std::uint64_t step); // with mutex_ held
    void next(const RunPtr& run, std::uint64_t step, const std::vector<uas::AaPayload>& payloads);
    void
    tell_ue(const RunPtr& run, std::uint64_t step, const std::vector<uas::AaPayload>& payloads);
    void send(const RunPtr& run, std::uint64_t step);
    void end(const RunPtr& run, std::uint64_t step, const uas::UavLoginStep& result);

    const std::unique_ptr<uas::UavAuthentication> nef_;
    const std::chrono::milliseconds t3594_;
    const Send send_;
    const Ended ended_;
    std::mutex mutex_;
    std::unordered_map<std::string, RunPtr> runs_; // by smContextRef
    boost::asio::thread_pool threads_{8};
};

} // namespace smf
