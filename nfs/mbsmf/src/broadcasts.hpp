#pragma once

// Broadcast sessions at the AMFs: TS 23.247 V19.3.0 7.3.1 to 7.3.3, 7.3.5 and 7.3.6, with
// Namf_MBSBroadcast of TS 29.518 V19.8.0 5.6 (ADR-1096).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "nf_config/state_map.hpp"
#include "ngap_core/broadcast.hpp"
#include "policy_control.hpp"
#include "sessions.hpp"

namespace mbsmf {

// A body with JSON, and the binary parts that it names by their content ID.
struct Parts {
    nlohmann::json data;
    std::map<std::string, std::vector<std::uint8_t>> binary;
};
// Nothing: it cannot be read.
std::optional<Parts> read_parts(const std::string& content_type, const std::string& body);

class Broadcasts {
public:
    struct Settings {
        std::chrono::seconds response{10}; // the AMFs say after it which base stations are silent
        std::chrono::seconds retry{30};
        nlohmann::json snssai;             // Snssai of a session that names none
        ngap::broadcast::QosFlow standard; // of a session without a quality
        nlohmann::json areas;              // array(Tai) of a session without an area
    };
    // Sends JSON with a binary part "n2"; empty: only JSON.
    using Post = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& url, const nlohmann::json& data, const std::vector<std::uint8_t>& n2)>;

    // `self_base`: the own address, for the news of the AMFs. Throws when `kept` cannot be read.
    Broadcasts(nf_config::StateMap& kept,
               Settings settings,
               Sessions& sessions,
               std::string nrf_base,
               std::string self_base,
               Send send,
               Post post);

    // `does` after each answer of an AMF, which can name new base stations. Before run().
    void on_answer(std::function<void()> does) { on_answer_ = std::move(does); }
    void set(Settings settings);
    // Brings the AMFs to what the sessions say, until `stop`. On a thread of its own.
    void run(const std::stop_token& stop, std::chrono::milliseconds interval);
    void wake(); // a session is new, other or gone
    // One round of run().
    void step(Time now);

    // ContextStatusNotification from `amf` about `unit`, as they are in the address that it got.
    // False: it is about nothing that is here.
    bool notified(const std::string& unit, const std::string& amf, const Parts& news);

    std::size_t base_stations() const;
    // {"<GlobalRanNodeId as text>": {"ran", "amf", "tunnels"}} of a group identity, for the user
    // plane.
    nlohmann::json nodes(const nlohmann::json& tmgi) const;

private:
    // What an AMF has to know of a TMGI: "area" (mbsServiceArea or mbsServiceAreaInfoList) and
    // "n2", the hexadecimal MBSSessionSetupOrModRequestTransfer.
    struct Wanted {
        nlohmann::json session_id;
        nlohmann::json snssai;
        nlohmann::json context;
        std::set<std::string> refs; // its sessions: one, or one for each area
        std::set<std::string> tais;
    };
    std::map<std::string, Wanted> wanted(Time now) const;
    std::optional<std::vector<nlohmann::json>> amfs() const; // {"id", "root", "tais"}

    void start(const std::string& unit, const Wanted& wanted, const nlohmann::json& amf);
    void change(const std::string& unit, const Wanted& wanted, const std::string& amf);
    void stop_at(const std::string& unit, const std::string& amf);
    // With the lock.
    void take(nlohmann::json& unit, const std::string& amf, const Parts& answer);
    void forget(nlohmann::json& unit, const std::string& amf);
    void keep(const std::string& unit);
    void tell(const std::string& unit, const std::set<std::string>& refs, Time now);

    nf_config::StateMap& kept_;
    Sessions& sessions_;
    const std::string nrf_base_;
    const std::string self_base_;
    const Send send_;
    const Post post_;
    std::function<void()> on_answer_ = [] {};
    mutable std::mutex mutex_;
    mutable std::set<std::string> without_area_; // sessions that were warned of
    Settings settings_;
    // By TMGI: {"amfs": {id: {"at", "has", "done", "lost"}}, "nodes": as nodes()}.
    std::map<std::string, nlohmann::json> units_;
    struct Try {
        nlohmann::json context; // what was wanted then
        Time next;
        Time since; // this context is wanted
    };
    std::map<std::string, Try> tries_;
    std::condition_variable_any woken_;
    bool awake_ = false;
};

} // namespace mbsmf
