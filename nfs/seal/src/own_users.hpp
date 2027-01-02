#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "groups.hpp"
#include "ue_tracking/resources.hpp"
#include "val_services.hpp"

namespace seal {

// SS_IdmParameterProvisioning, TS 29.549 V19.9.0 7.8.1 (TS29549_SS_IdmParameterProvisioning.yaml):
// an application server says who the users of its services are, next to those of the operator.
class OwnUsers {
public:
    struct Limits {
        std::size_t most = 0;       // configurations
        std::size_t most_users = 0; // of one configuration
    };
    // Throws when `state` cannot be read.
    OwnUsers(nf_config::StateMap& state, Limits limits);

    struct Made {
        std::string id;
        nlohmann::json content; // VALServicesConfig
    };
    tl::expected<Made, Refusal>
    create(const ValServices& services, const std::string& caller, nlohmann::json content);
    tl::expected<nlohmann::json, Refusal> read(const std::string& caller,
                                               const std::string& id) const;
    // array(VALServicesConfig) of `owner`; empty `ids` do not select.
    nlohmann::json list(const std::string& owner, const std::set<std::string>& ids) const;
    tl::expected<nlohmann::json, Refusal> replace(const ValServices& services,
                                                  const std::string& caller,
                                                  const std::string& id,
                                                  nlohmann::json content);
    tl::expected<void, Refusal> end(const std::string& caller, const std::string& id);

    // `services` of the operator with these users too. Who no longer acts for a service has no
    // users in it, and a user of the operator stays as the operator has it.
    ValServices with(ValServices services) const;

private:
    std::optional<Refusal>
    check(const ValServices& services, const std::string& caller, nlohmann::json& content) const;

    const Limits limits_;
    ue_tracking::Resources kept_; // {owner, content}
};

} // namespace seal
