#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "policies.hpp"
#include "services.hpp"
#include "ue_tracking/mailbox.hpp"

namespace sealdd {

// Data that this server keeps for applications: SDD_DataStorage, TS 29.548 6.2
// (TS29548_SDD_DataStorage.yaml).
class Storage {
public:
    struct Settings {
        std::size_t most = 0;        // stored data, and places for data
        std::size_t most_octets = 0; // of one
        std::size_t most_of_one = 0; // octets of all of one owner
        std::chrono::seconds longest{0};
    };
    enum class Right { Retrieve, Update, Delete };
    // DataMngtNotif to the URI that the owner gave; called on the thread of `look`.
    using Notify = std::function<void(
        const std::string& owner, const std::string& uri, const nlohmann::json& notification)>;

    struct Caller {
        std::string id;
        bool is_server = false; // another server of this kind (SEALDD_SERVER)
    };

    Storage(nf_config::StateMap& state, Settings settings, Notify notify);

    // `content` is a DataStorage. Gives its ID.
    tl::expected<std::string, Refusal> add(const Caller& caller, nlohmann::json content);
    // A place for `octets`, to be filled once by who asked for it or by `filler`.
    tl::expected<std::string, Refusal>
    reserve(const Caller& caller, std::size_t octets, const std::string& filler = {});
    tl::expected<nlohmann::json, Refusal>
    get(const Caller& caller, const std::string& id, Right right = Right::Retrieve);
    // Those that the caller may read. Empty lists: all of them.
    nlohmann::json find(const Caller& caller,
                        const std::set<std::string>& ids,
                        const std::set<std::string>& app_ids);
    // `change` makes the new DataStorage of the one before.
    struct Replaced {
        bool filled = false; // a place
        std::string owner;
    };
    tl::expected<Replaced, Refusal>
    replace(const Caller& caller,
            const std::string& id,
            const std::function<nlohmann::json(nlohmann::json before)>& change);
    tl::expected<void, Refusal> remove(const Caller& caller, const std::string& id);

    // Forgets what is over, and tells the owners how often their data was used.
    void look(Clock::time_point now);

private:
    std::optional<Refusal> check(const nlohmann::json& content) const;
    std::optional<Refusal> room(const std::string& owner, std::size_t octets) const;
    tl::expected<nlohmann::json, Refusal>
    may(const Caller& caller, const std::string& id, Right right) const;
    void
    count(const std::string& id, nlohmann::json& kept, const char* kind, const std::string& who);

    const Settings settings_;
    const Notify notify_;
    mutable std::mutex mutex_;
    ue_tracking::Resources kept_;
};

} // namespace sealdd
