// ADR-1029: settings that take effect while the program runs.
//
// A program says which settings it can take at any time, and how. When an operator has changed the
// settings, the node-config service gives the new ones with the answer to the next report. What the
// program can take, it takes; what it cannot waits for a restart, and the console names it.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace nf_config {

class LiveSettings {
public:
    // What a taker throws when the change is good, but not while the program runs.
    struct NeedsRestart : std::runtime_error {
        using std::runtime_error::runtime_error;
    };
    // Gets all settings as they are to be. It throws to refuse them, and then has changed nothing.
    using Taker = std::function<void(const nlohmann::json& settings)>;

    // As long as it exists, the taker is called. Its end waits for a call that is under way, so the
    // taker may use what lives longer than this.
    class Registration {
    public:
        Registration() = default;
        Registration(LiveSettings& of, std::uint64_t id) : of_(&of), id_(id) {}
        Registration(Registration&& other) noexcept { *this = std::move(other); }
        Registration& operator=(Registration&& other) noexcept;
        Registration(const Registration&) = delete;
        Registration& operator=(const Registration&) = delete;
        ~Registration();

    private:
        LiveSettings* of_ = nullptr;
        std::uint64_t id_ = 0;
    };

    static LiveSettings& instance();

    // The settings that the program started with.
    void start(nlohmann::json settings, int version);
    // `take` is for changes of any of `settings`, which are taken together. One that came before
    // this call is taken in it.
    [[nodiscard]] Registration on_change(std::vector<std::string> settings, Taker take);
    // The settings are `wanted` now.
    void change_to(const nlohmann::json& wanted, int version);
    // {"version": the one that is in effect in full, "seen": the newest one, "live": the settings
    // that need no restart, "waiting": those that do, "refused": {setting: why}}
    nlohmann::json report() const;

private:
    struct Entry {
        std::vector<std::string> settings;
        Taker take;
    };
    void remove(std::uint64_t id);
    void take_changes(); // with mutex_

    mutable std::mutex mutex_;
    std::map<std::uint64_t, Entry> takers_;
    std::uint64_t last_ = 0;
    nlohmann::json running_ = nlohmann::json::object();
    nlohmann::json wanted_ = nlohmann::json::object();
    int version_ = 0;
    int seen_ = 0;
    std::vector<std::string> waiting_;
    std::map<std::string, std::string> refused_;
};

[[nodiscard]] inline LiveSettings::Registration on_change(std::vector<std::string> settings,
                                                          LiveSettings::Taker take) {
    return LiveSettings::instance().on_change(std::move(settings), std::move(take));
}

} // namespace nf_config
