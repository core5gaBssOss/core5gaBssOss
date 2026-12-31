// ADR-1022: a node's side of the central settings.
//
// config/<service>.json has a node's addresses and its initial settings; an environment variable
// <SERVICE>_<KEY> is one of them. With `node_config_base_url` (one address, or several with commas
// between) the node gives them to the node-config service when it starts, and runs with what comes
// back: the initial settings with the operators' changes. Then it reports every few seconds how it
// is, takes the settings that changed since (live_settings.hpp), and stops in order when an
// operator has asked for a restart.
#pragma once

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>

namespace nf_config {

// What a node reports about itself.
class NodeFacts {
public:
    static NodeFacts& instance();

    // A setting that only an environment variable decides: a change in the console has no effect.
    void from_environment(const std::string& setting);
    // The environment variables whose settings came from the node-config service, so that they are
    // read no more.
    void set_central(std::set<std::string> variables);
    bool has_central(const std::string& variable) const;
    void answered(int status) {
        answers_[status >= 500 ? 2 : status >= 400 ? 1 : 0].fetch_add(1, std::memory_order_relaxed);
    }
    nlohmann::json report() const;

private:
    mutable std::mutex mutex_;
    std::set<std::string> settings_, central_;
    std::array<std::atomic<std::uint64_t>, 3> answers_{}; // good, 4xx, 5xx
};

// "nwdaf-mtlf" for the file nwdaf-mtlf.json of the service nwdaf, a second instance with settings
// of its own; else the service.
std::string node_name(const std::string& service, const std::string& file);

// A node's own addresses, and how it finds the node-config service: they stay as its file has them.
bool is_local(const std::string& setting);

// The environment variable that a setting of `service` can come from: AMF_ADVERTISED_IPV4.
std::string variable_of(const std::string& service, const std::string& key);

// `initial` with the values of the environment variables <SERVICE>_<KEY> of its keys.
nlohmann::json with_environment(const std::string& service, nlohmann::json initial);

// The settings that the node runs with. `initial` as it is without `node_config_base_url`. Ends the
// program when the service does not answer for a minute, or refuses: to run with the initial
// settings would undo the operators' changes without a word.
nlohmann::json
central_settings(const std::string& service, const std::string& file, nlohmann::json initial);

// ADR-1060: raises the limit of open files of this program to the most that it may have, up to a
// million. What it has then. It is 1,024 by default, for programs that use select(); ours do not.
std::uint64_t raise_open_files_limit();

} // namespace nf_config
