#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "groups.hpp"
#include "phone_orders.hpp"
#include "ue_tracking/report_rules.hpp"
#include "ue_tracking/resources.hpp"
#include "val_services.hpp"

namespace seal {

using ue_tracking::Clock;

// What an application server can have standing at the core for its users or for a group. Calls of
// one object come one at a time, except check(), who() and until().
class StandingKind {
public:
    virtual ~StandingKind() = default;
    // What is wrong with a request. Writes into it what the server decides.
    virtual std::optional<Refusal> check(nlohmann::json& content) const = 0;
    virtual Who who(const nlohmann::json& content) const = 0;
    virtual std::string service(const nlohmann::json& content) const = 0; // empty: each
    // When it ends; asked when it is made and at each change. max(): never.
    virtual Clock::time_point until(const nlohmann::json& content) const = 0;
    // What the change of `before` to `after` leaves as it is at the core.
    virtual bool same(const nlohmann::json& before, const nlohmann::json& after) const = 0;

    // Agrees with the core for all the phones together, and writes the result into `content`.
    // The URI of the agreement, or empty.
    virtual tl::expected<std::string, Refusal> agree(nlohmann::json& content,
                                                     std::size_t phones) = 0;
    virtual tl::expected<std::string, Refusal> order(const std::string& gpsi,
                                                     const nlohmann::json& content) = 0; // its URI
    virtual bool cancel(const std::string& uri) = 0; // of agree() or order(); true: it is gone
};

// The requests of one kind. It keeps them, follows the members of a group, and does later what the
// core did not do at once.
class Standing {
public:
    using Services = std::function<std::shared_ptr<const ValServices>()>;
    struct Settings {
        std::size_t most = 0;
        std::chrono::milliseconds again{10000}; // after something that the core did not do
    };
    // Throws when `state` cannot be read.
    Standing(nf_config::StateMap& state,
             Settings settings,
             Services services,
             const Groups& groups,
             StandingKind& kind);

    struct Made {
        std::string id;
        nlohmann::json content;
    };
    tl::expected<Made, Refusal> create(const std::string& caller, nlohmann::json content);
    tl::expected<nlohmann::json, Refusal> read(const std::string& caller,
                                               const std::string& id) const;
    // `edit` makes the new content of the present one.
    using Edit = std::function<nlohmann::json(nlohmann::json)>;
    tl::expected<nlohmann::json, Refusal>
    change(const std::string& caller, const std::string& id, const Edit& edit);
    tl::expected<void, Refusal> end(const std::string& caller, const std::string& id);

    struct Entry {
        std::string id, owner;
        nlohmann::json content;
        nlohmann::json notes; // of note(), or null
    };
    std::vector<Entry> all() const;                         // those that are not over
    void note(const std::string& id, nlohmann::json notes); // kept until the next change()

    // The members of a group, or the users of a service, are others than before.
    void look_soon();

private:
    tl::expected<std::set<std::string>, Refusal> phones(const std::string& caller,
                                                        const nlohmann::json& content) const;
    static bool is_over(const nlohmann::json& kept);
    bool cancel_all(std::set<std::string>& agreements);             // true: none is left
    bool settle(const std::string& id, const nlohmann::json& kept); // true: nothing is left to do
    void settle_all(const std::stop_token& stop);

    const Settings settings_;
    const Services services_;
    const Groups& groups_;
    StandingKind& kind_;
    // {owner, content, until: seconds since 1970, orders, agreement, old: agreements that have to
    // be cancelled, over, notes}
    ue_tracking::Resources kept_;
    std::mutex changing_; // also of the orders of kind_
    std::mutex waking_;
    std::condition_variable_any wake_;
    bool look_ = true;
    std::jthread settling_; // last: it uses the others
};

} // namespace seal
