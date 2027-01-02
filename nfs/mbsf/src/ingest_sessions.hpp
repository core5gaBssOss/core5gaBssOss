#pragma once

// MBS user services and their user data ingest sessions (ADR-1099): each distribution session in
// them gets a session of the MB-SMF and one of the MBSTF when its time comes, and loses them when
// it is over. TS 26.502 V19 4.5.9, 4.6 and 5.3; TS 29.580 V19 5.2 and 5.3.

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "nf_config/state_map.hpp"
#include "schedule.hpp"
#include "ue_tracking/mailbox.hpp"
#include "ue_tracking/resources.hpp"

namespace mbsf {

struct Refusal {
    int status = 400;
    std::string cause;
    std::string why;
    nlohmann::json causes = nullptr; // map(MbsDistSessFailure), when it is about single ones
};

// The functions that do the work. A reference is a URI.
struct Network {
    struct Made {
        std::string ref;
        nlohmann::json body;
    };
    template <typename T> using Result = tl::expected<T, Refusal>;

    std::function<Result<nlohmann::json>(const nlohmann::json& body)> tmgi; // TmgiAllocate(d)
    std::function<Result<Made>(const nlohmann::json& session)> reserve;     // ExtMbsSession
    std::function<Result<Made>(const nlohmann::json& session)> distribute;  // DistSession
    // array(PatchItem) for one of the two.
    std::function<Result<void>(const std::string& ref, const nlohmann::json& changes)> change;
    std::function<bool(const std::string& ref)> remove; // true: it is not there any more
    std::function<bool(const nlohmann::json& tmgi)> give_back;
    // Whether `payer` may have the broadcast that `go` puts on the air. `go` returns the HTTP
    // status.
    std::function<bool(const std::string& payer, const std::string& id, std::function<int()> go)>
        charged;
};

class IngestSessions {
public:
    struct Settings {
        std::size_t most = 100;          // ingest sessions, and services
        std::size_t most_parts = 20;     // distribution sessions in one
        std::chrono::seconds before{60}; // before its start a session gets what it needs
        std::chrono::seconds again{30};  // after a failure
        std::string callbacks;           // URI for the MB-SMF and the MBSTF, without "/"
        std::string descriptions;        // URI of the session descriptions, without "/"
        std::uint32_t first_group = 0;   // IPv4 multicast addresses for those without one
        std::uint32_t groups = 0;        // how many
        std::string source;              // the sender in their packets, an IPv4 address
        std::uint16_t port = 0;          // their UDP port
        std::chrono::milliseconds tick{1000};
    };

    // Throws when what is kept cannot be read.
    IngestSessions(nf_config::StateMap& services,
                   nf_config::StateMap& sessions,
                   Settings settings,
                   Network network,
                   ue_tracking::Mailbox& news);

    struct Made {
        std::string id;
        nlohmann::json body;
    };
    template <typename T> using Result = tl::expected<T, Refusal>;

    // Nmbsf_MBSUserService.
    Result<Made> create_service(const std::string& consumer, const nlohmann::json& wanted);
    Result<nlohmann::json> service(const std::string& consumer, const std::string& id) const;
    nlohmann::json services(const std::string& consumer) const;
    Result<nlohmann::json>
    replace_service(const std::string& consumer, const std::string& id, nlohmann::json wanted);
    std::optional<Refusal> remove_service(const std::string& consumer, const std::string& id);

    // Nmbsf_MBSUserDataIngestSession. `wanted`: MBSUserDataIngSession.
    Result<Made> create(const std::string& consumer, const nlohmann::json& wanted, Time now);
    Result<nlohmann::json> get(const std::string& consumer, const std::string& id) const;
    nlohmann::json all(const std::string& consumer) const;
    Result<nlohmann::json> replace(const std::string& consumer,
                                   const std::string& id,
                                   const nlohmann::json& wanted,
                                   Time now);
    std::optional<Refusal> remove(const std::string& consumer, const std::string& id, Time now);

    Result<Made> subscribe(const std::string& consumer, const nlohmann::json& wanted);
    Result<nlohmann::json> subscription(const std::string& consumer, const std::string& id) const;
    nlohmann::json subscriptions(const std::string& consumer) const;
    Result<nlohmann::json> replace_subscription(const std::string& consumer,
                                                const std::string& id,
                                                const nlohmann::json& wanted);
    std::optional<Refusal> unsubscribe(const std::string& consumer, const std::string& id);

    // What the MBSTF (DistSessionEventType) or the MB-SMF (BroadcastDelStatus) says of the
    // distribution session `part`. False: there is none.
    bool heard(const std::string& part, const std::string& event, Time now);
    // The data of `part` has to go to another tunnel of the MB-UPF: TunnelAddress.
    bool moved(const std::string& part, const nlohmann::json& tunnel);
    // The SDP of a distribution session.
    std::optional<std::string> description(const std::string& part) const;

    void step(Time now);
    struct Counts {
        std::int64_t sessions = 0;
        std::int64_t on_air = 0; // distribution sessions
    };
    Counts counts() const;

private:
    std::optional<Refusal> check(const nlohmann::json& wanted, const nlohmann::json& service) const;
    void work(const std::string& id, nlohmann::json& kept, Time now);
    std::optional<Refusal> establish(const std::string& id,
                                     const nlohmann::json& kept,
                                     const std::string& name,
                                     nlohmann::json& part,
                                     Time now);
    std::optional<Refusal>
    activate(const nlohmann::json& kept, const std::string& name, nlohmann::json& part);
    void stop(const std::string& id, nlohmann::json& kept, nlohmann::json& part, Time now);
    void forget(nlohmann::json& kept, nlohmann::json& part); // it is no more
    void clean(nlohmann::json& kept);
    std::optional<Refusal> identity(const nlohmann::json& wanted, nlohmann::json& part, Time now);
    nlohmann::json address(const nlohmann::json& part) const; // UpTrafficFlowInfo
    std::uint32_t free_group() const;
    nlohmann::json shown(const nlohmann::json& kept, bool after_change) const;
    nlohmann::json announcement(const nlohmann::json& kept) const;
    void tell(const std::string& id,
              const std::string& event,
              const nlohmann::json& part,
              Time now,
              const std::string& more = "");
    void run(const std::stop_token& stop);

    const Settings settings_;
    const Network network_;
    ue_tracking::Mailbox& news_;
    std::mutex changing_; // one change after the other, with the requests that belong to it
    ue_tracking::Resources services_;
    ue_tracking::Resources sessions_;
    std::uint32_t last_group_ = 0;
    std::jthread thread_; // last: it uses the others
};

// MBSUserDataIngStatNotif from what was told.
nlohmann::json status_notification(const nlohmann::json& news);

// The TMGI as "a=mbs-servicetype" has it, TS 26.517 6.2.2.2.
std::uint64_t tmgi_number(const nlohmann::json& tmgi);

std::optional<std::uint32_t> ipv4_number(const std::string& text);

} // namespace mbsf
