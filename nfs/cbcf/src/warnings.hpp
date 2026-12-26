#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <variant>
#include <vector>

#include "nf_config/state_map.hpp"
#include "ngap_core/warning.hpp"

namespace cbcf {

using Clock = std::chrono::system_clock;

struct Refused {
    int status;
    std::string detail;
    std::string attribute; // of the request, when one is wrong
};

// One message to the gNBs of an AMF.
struct Order {
    std::string warning;
    bool cancel = false;
    ngap::warning::WriteReplace message; // of a cancel: its identifier, serial number and area
};

// The warnings of the cell broadcast entities and which AMF has which of them (ADR-0910). The
// interface to those entities is outside the scope of 3GPP (TS 23.041 3.1), so the JSON is ours:
// docs/operations/public-warnings.md.
class Warnings {
public:
    Warnings(nf_config::StateMap& state, std::size_t most);

    tl::expected<nlohmann::json, Refused>
    create(const nlohmann::json& request, const std::string& by, Clock::time_point now);
    // The same warning with other content: the next update number.
    tl::expected<nlohmann::json, Refused> replace(const std::string& id,
                                                  const nlohmann::json& request,
                                                  const std::string& by,
                                                  Clock::time_point now);
    // False: there is no such warning. One that has ended stays ended.
    bool cancel(const std::string& id, Clock::time_point now);
    std::optional<nlohmann::json> get(const std::string& id, Clock::time_point now);
    nlohmann::json all(Clock::time_point now);

    // What `amf` still has to get, in this order. Also ends the warnings whose time has come.
    std::vector<Order> orders(const std::string& amf, Clock::time_point now);
    void delivered(const std::string& amf, const Order& order);
    // All that is on air, for a gNB that has lost it.
    std::vector<Order> on_air(Clock::time_point now);
    // The next time at which a warning ends.
    std::optional<Clock::time_point> next_end();

    // What a gNB says. `node` is its GlobalRanNodeId when it broadcasts nothing, else null.
    void answered(const ngap::warning::Message& message, const nlohmann::json& node);
    void lost(const std::vector<ngap::warning::Cell>& cells);

private:
    enum class State { Active, Cancelled, Ended };
    struct Cancel {
        std::uint16_t serial = 0;
        ngap::warning::Area area;
        nlohmann::json request;
        std::set<std::string> done; // by AMF
    };
    struct Warning {
        nlohmann::json request;
        std::string by;
        ngap::warning::WriteReplace message;
        State state = State::Active;
        Clock::time_point started;
        std::optional<Clock::time_point> ends;
        std::optional<Clock::time_point> ended;
        std::vector<Cancel> cancels;
        std::set<std::string> sent; // by AMF
        std::map<std::string, nlohmann::json> cells;
        std::map<std::string, nlohmann::json> silent; // gNBs without a cell for it
    };
    void keep(const std::string& id, const Warning& warning);
    void end(const std::string& id, Warning& warning, State state, Clock::time_point now);
    void tidy(Clock::time_point now);
    nlohmann::json shown(const std::string& id, const Warning& warning) const;

    nf_config::StateMap& state_;
    std::size_t most_;
    std::mutex mutex_;
    std::map<std::string, Warning> all_;
};

// The message of a request, still without a serial number.
tl::expected<ngap::warning::WriteReplace, Refused> message_of(const nlohmann::json& request);
// The GeographicalScope code of a request, TS 23.041 9.4.1.2.1.
std::optional<std::uint16_t> scope_of(const nlohmann::json& request);

} // namespace cbcf
