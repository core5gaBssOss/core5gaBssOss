#pragma once

// The MBS distribution sessions of this MBSTF and who wants to hear of them, Nmbstf_MBSDistribution-
// Session of TS 29.581 V19 5.2.2 (ADR-1098). Kept over a restart.

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "distribution.hpp"
#include "nf_config/state_map.hpp"
#include "ue_tracking/mailbox.hpp"
#include "ue_tracking/resources.hpp"

namespace mbstf {

struct Refusal {
    int status = 400;
    std::string cause;
    std::string why;
};

class DistSessions {
public:
    struct Settings {
        std::size_t most = 100;
        Distribution::Settings work;
        std::string push_base; // where providers push objects to, ends with "/"
    };
    using Time = std::chrono::sys_seconds;

    // Goes on with the sessions in `kept`. Throws when they cannot be read.
    DistSessions(nf_config::StateMap& kept,
                 Settings settings,
                 ue_tracking::Mailbox& news,
                 Distribution::Fetch fetch);
    ~DistSessions();

    struct Made {
        std::string ref;
        nlohmann::json session; // as its maker may see it
    };
    tl::expected<Made, Refusal> create(const std::string& consumer, const nlohmann::json& wanted);
    tl::expected<nlohmann::json, Refusal> get(const std::string& consumer,
                                              const std::string& ref) const;
    // `changes`: array(PatchItem).
    tl::expected<nlohmann::json, Refusal>
    update(const std::string& consumer, const std::string& ref, const nlohmann::json& changes);
    std::optional<Refusal> destroy(const std::string& consumer, const std::string& ref);

    tl::expected<Made, Refusal> subscribe(const std::string& consumer,
                                          const std::string& ref,
                                          const nlohmann::json& wanted);
    tl::expected<nlohmann::json, Refusal> change_subscription(const std::string& consumer,
                                                              const std::string& ref,
                                                              const std::string& id,
                                                              const nlohmann::json& changes);
    std::optional<Refusal> unsubscribe(const std::string& consumer,
                                       const std::string& ref,
                                       const std::string& id);

    // An object from a provider for the secret `key` of its objIngestBaseUrl.
    bool push(const std::string& key, const std::string& name, Fetched object);

    struct Counts {
        std::size_t sessions = 0;
        std::uint64_t octets = 0;
        std::uint64_t dropped = 0;
    };
    Counts counts() const;

private:
    tl::expected<nlohmann::json, Refusal> of(const std::string& consumer,
                                             const std::string& ref) const;
    nlohmann::json shown(const nlohmann::json& kept) const;
    std::shared_ptr<Distribution>
    start(const std::string& ref, const nlohmann::json& session, std::uint16_t port);
    void tell(const std::string& ref, const std::string& event);

    const Settings settings_;
    ue_tracking::Mailbox& news_;
    const Distribution::Fetch fetch_;
    std::mutex changing_;
    ue_tracking::Resources sessions_;
    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<Distribution>> work_;
    Counts ended_; // of those that are over
};

// StatusNotifyReqData with what the mailbox has.
nlohmann::json status_notification(const nlohmann::json& news);

} // namespace mbstf
