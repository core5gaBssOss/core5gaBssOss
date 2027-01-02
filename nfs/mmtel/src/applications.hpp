#pragma once

// The data channel applications of each provider and their packages (MMTel_DCAppManagement, TS
// 29.392 V19.4.0 5.2 and 6.1). The DCSF reads a package here when a phone asks for it.

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>

#include "ue_tracking/resources.hpp"

namespace mmtel {

class Applications {
public:
    using Clock = std::chrono::system_clock;
    struct Settings {
        std::size_t most = 0;
        std::size_t most_octets = 0; // of a package
    };
    Applications(nf_config::StateMap& state, Settings settings);

    // Bodies are those of the API; `provider` is its reqId. Each application succeeds or fails for
    // itself. Another provider's application is as one that is not there.
    nlohmann::json configure(const std::string& provider, const nlohmann::json& wanted);
    nlohmann::json update(const std::string& provider, const nlohmann::json& wanted);
    nlohmann::json remove(const std::string& provider, const nlohmann::json& wanted);
    nlohmann::json retrieve(const std::string& provider, const nlohmann::json& wanted) const;

    // Whether this provider may use it now; if not, why.
    std::optional<std::string>
    unusable(const std::string& provider, const std::string& id, Clock::time_point now) const;

    struct Package {
        std::string type;
        std::string body;
    };
    std::optional<Package> package(const std::string& id, Clock::time_point now) const;

private:
    std::optional<nlohmann::json> of(const std::string& provider, const std::string& id) const;
    // What is wrong with this package or date.
    std::optional<std::string> wrong(const nlohmann::json& profile) const;

    const Settings settings_;
    ue_tracking::Resources all_; // {"provider", "profile"}
};

} // namespace mmtel
