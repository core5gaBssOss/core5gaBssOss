#pragma once

// The data of multicast and broadcast sessions: brings the MB-UPF to what the sessions and the
// base stations say. TS 23.247 V19.3.0 7.1.1.2 steps 14 and 15 and 7.3.1 steps 9 and 10, TS 29.244
// V19.6.0 5.34.2, and the restoration of TS 23.527 8.2.2 (ADR-1097).

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <tl/expected.hpp>

#include "n4mb.hpp"
#include "nf_config/state_map.hpp"
#include "ngap_core/broadcast.hpp"
#include "sessions.hpp"

namespace mbsmf {

class UserPlane {
public:
    struct Settings {
        ngap::broadcast::QosFlow standard; // as Broadcasts has it
        std::chrono::seconds check{10};    // whether the MB-UPF is there
        std::chrono::seconds count{60};    // what was sent
    };
    // The base stations of a TMGI, as Broadcasts::nodes().
    using Nodes = std::function<nlohmann::json(const nlohmann::json& tmgi)>;
    // The session `ref` is over, and so much was sent.
    using Ended = std::function<void(const std::string& ref, std::uint64_t octets)>;

    // Throws when `kept` cannot be read.
    UserPlane(nf_config::StateMap& kept,
              Settings settings,
              N4mb& upf,
              Sessions& sessions,
              Nodes nodes,
              Ended ended);

    void set(Settings settings);

    // The tunnel for the data of the new session `ref`: array(TunnelAddress), null when it takes
    // its data from a multicast group, or has none.
    tl::expected<nlohmann::json, Refusal> open(const std::string& ref, Time now);

    void run(const std::stop_token& stop, std::chrono::milliseconds interval);
    void wake();
    void step(Time now);

    // Octets that were sent to at least one base station, until the last count; nothing: there is
    // no data of this session.
    std::optional<std::uint64_t> sent(const std::string& ref) const;

    bool connected() const;

private:
    struct Wanted; // what the UPF has to have of a session
    std::optional<Wanted> wanted(const std::string& ref,
                                 const std::map<std::string, nlohmann::json>& all) const;
    // These with the lock `working_`.
    std::optional<Refusal>
    establish(const std::string& ref, const Wanted& wanted, const std::string& upf, Time now);
    void change(const std::string& ref, const Wanted& wanted);
    void count(const std::string& ref);
    void end(const std::string& ref);
    std::optional<std::string> association(Time now, bool at_once);
    void keep(const std::string& ref);
    void lost(const std::string& ref, const std::string& why); // established again

    nf_config::StateMap& kept_;
    Sessions& sessions_;
    N4mb& upf_;
    const Nodes nodes_;
    const Ended ended_;
    std::mutex working_; // one exchange with the UPF after the other
    mutable std::mutex mutex_;
    Settings settings_;
    // By session: "cp" and "up" (SEIDs; up 0: the UPF has nothing), "upf" (its start), "tunnel"
    // ({"address", "port"}), "rules" (by ID), "stations" (by base station), "next", "octets",
    // "refused".
    std::map<std::string, nlohmann::json> units_;
    bool connected_ = false;
    Time checked_{};
    Time counted_{};
    std::condition_variable_any woken_;
    bool awake_ = false;
};

} // namespace mbsmf
