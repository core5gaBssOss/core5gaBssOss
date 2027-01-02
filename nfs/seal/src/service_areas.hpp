#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

#include "groups.hpp"
#include "ue_tracking/mailbox.hpp"
#include "val_services.hpp"

namespace seal {

// SS_VALServiceAreaConfiguration, TS 29.549 V19.9.0 7.1.3: an application server gives names to
// areas, and hears with other SEAL servers when one changes.
class ServiceAreas {
public:
    // Who asks. A SEAL server of the operator sees the areas of everybody.
    struct Caller {
        std::string id;
        bool is_application = false; // acts for a service
        bool is_seal = false;
    };
    // Throws when a state cannot be read.
    ServiceAreas(nf_config::StateMap& areas,
                 std::size_t most,
                 nf_config::StateMap& subscriptions,
                 Mailbox::Settings settings,
                 Mailbox::Deliver deliver);

    // `areas`: array(ValServiceArea). Each answer: the IDs that were handled.
    tl::expected<nlohmann::json, Refusal> configure(const Caller& caller,
                                                    const nlohmann::json& areas);
    tl::expected<nlohmann::json, Refusal> update(const Caller& caller, const nlohmann::json& areas);
    tl::expected<nlohmann::json, Refusal> remove(const Caller& caller, const nlohmann::json& areas);
    // array(ValServiceArea). No `ids`: all.
    tl::expected<nlohmann::json, Refusal> list(const Caller& caller,
                                               const std::set<std::string>& ids) const;
    // array(LocationArea5G) of an area of `caller`.
    std::optional<nlohmann::json> find(const std::string& caller, const std::string& id) const;

    // `content`: ValServiceAreaSubsc; `patch`: ValServiceAreaSubscPatch.
    tl::expected<std::string, Refusal> subscribe(const Caller& caller, nlohmann::json& content);
    tl::expected<nlohmann::json, Refusal> subscription(const Caller& caller,
                                                       const std::string& id) const;
    tl::expected<nlohmann::json, Refusal>
    replace(const Caller& caller, const std::string& id, nlohmann::json content);
    tl::expected<nlohmann::json, Refusal>
    change(const Caller& caller, const std::string& id, const nlohmann::json& patch);
    tl::expected<void, Refusal> unsubscribe(const Caller& caller, const std::string& id);

private:
    struct Area {
        std::string owner;
        nlohmann::json area; // ValServiceArea
    };
    tl::expected<nlohmann::json, Refusal>
    put(const Caller& caller, const nlohmann::json& areas, bool may_be_new);
    tl::expected<Mailbox::Subscription, Refusal> checked(const Caller& caller,
                                                         nlohmann::json content) const;
    void tell(const char* event, const nlohmann::json& areas);

    nf_config::StateMap& state_;
    const std::size_t most_;
    mutable std::mutex mutex_;
    std::map<std::string, Area> areas_;
    Mailbox mailbox_;
};

} // namespace seal
