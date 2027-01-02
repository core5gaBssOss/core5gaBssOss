#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "gnb_association_registry.hpp"
#include "nf_config/state_map.hpp"
#include "ngap_core/broadcast.hpp"

namespace amf {

// Broadcast MBS sessions between the MB-SMF (N11mb) and the gNBs (N2): TS 29.518 V19.8.0 5.6.2,
// TS 23.247 V19.3.0 7.3.1 to 7.3.3 and 7.3.6 (ADR-1096).
class BroadcastRelay {
public:
    struct Settings {
        // The longest that a request of the MB-SMF waits for the first gNB.
        std::chrono::milliseconds first_answer{3000};
        std::size_t most = 1000; // contexts
    };
    // `kept`: null, the contexts end with the AMF.
    BroadcastRelay(ngap::GnbAssociationRegistry& gnbs,
                   Settings settings,
                   nf_config::StateMap* kept,
                   sbi_core::http2::TlsConfig tls);
    ~BroadcastRelay();

    // `data` is a ContextCreateReqData or a ContextUpdateReqData, `transfer` its binary part.
    // `location` makes the Location of a new context from its ID.
    sbi_core::http2::Response
    create(const nlohmann::json& data,
           const std::vector<std::uint8_t>& transfer,
           const std::function<std::string(const std::string&)>& location);
    sbi_core::http2::Response update(const std::string& ref,
                                     const nlohmann::json& changes,
                                     const std::vector<std::uint8_t>& transfer);
    sbi_core::http2::Response release(const std::string& ref);

    // `node` is the GlobalRanNodeId of a gNB. False: the message cannot be read.
    bool from_gnb(const nlohmann::json& node, const std::vector<std::uint8_t>& pdu);
    // A gNB is there, for the first time or again: it has no broadcast session now.
    void gnb_up(const nlohmann::json& node);

    std::size_t count();

private:
    using Clock = std::chrono::steady_clock;
    using Nodes = std::map<std::string, nlohmann::json>; // GlobalRanNodeId by its text

    struct Answer { // N2MbsSmInfo and its binary part
        nlohmann::json info;
        std::vector<std::uint8_t> transfer;
    };
    struct Operation { // a start or an update that not all gNBs have answered
        bool start = true;
        bool sending = true;
        bool replied = false; // the MB-SMF has its HTTP answer, what comes now is a notification
        Nodes waiting{};
        std::vector<Answer> answers{}; // until `replied`
        std::size_t good = 0;
        std::optional<Clock::time_point> until{}; // of maxResponseTime
    };
    struct Context {
        nlohmann::json data; // ContextCreateReqData with the changes since
        std::vector<std::uint8_t> transfer;
        ::ngap::broadcast::SessionId session{};
        std::vector<::ngap::broadcast::Area> areas{};
        Nodes nodes{}; // that have the session, or were asked to
        std::optional<Operation> operation{};
    };
    struct Reading {
        ::ngap::broadcast::SessionId session;
        std::vector<::ngap::broadcast::Area> areas;
    };
    static tl::expected<Reading, std::string> read(const nlohmann::json& data);
    static bool serves(const ngap::RanNodeInfo& node,
                       const std::vector<::ngap::broadcast::Area>& areas);

    std::vector<std::uint8_t> setup_of(const Context& context) const;
    // To `nodes`, without the lock.
    void release_at(const ::ngap::broadcast::SessionId& session, const Nodes& nodes);
    // Waits for the first gNB that says yes or the last that says no. With the lock.
    void wait(std::unique_lock<std::mutex>& lock, const std::string& ref);
    // What the operation has until now, as an HTTP answer. With the lock.
    sbi_core::http2::Response answer(Context& context, int status, nlohmann::json data);
    void keep(const std::string& ref, const Context& context);
    // With the lock.
    void notify(const Context& context,
                nlohmann::json news,
                const std::vector<std::uint8_t>& transfer = {});
    void watch(const std::stop_token& stop); // tells who did not answer in time

    ngap::GnbAssociationRegistry& gnbs_;
    const Settings settings_;
    nf_config::StateMap* const kept_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::map<std::string, Context> contexts_;
    sbi_core::BoundedWorker worker_{10000};
    std::jthread watcher_; // last: ends before what it uses
};

} // namespace amf
