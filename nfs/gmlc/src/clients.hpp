#pragma once

// ADR-1114: who may locate whom (TS 23.273 5.4): the operator's table of clients (gmlc.client) and
// what the subscriber has agreed to (LcsPrivacyData of TS 29.503, from the UDM).

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gmlc {

using WallTime = std::chrono::system_clock::time_point;

struct Client {
    std::string kind; // ExternalClientType
    bool allowed = false;
    std::optional<double> finest_m;
    std::optional<std::size_t> per_minute;
    std::optional<WallTime> valid_until;
};

class Clients {
public:
    Clients() = default;
    explicit Clients(const std::vector<nlohmann::json>& rows);
    const Client* of(const std::string& id) const;

private:
    std::unordered_map<std::string, Client> clients_;
};

// Who asks, in an InputData: afId or externalClientIdentification. Empty: nobody is named.
std::string client_of(const nlohmann::json& request);

// Nothing: the client may ask. Else the cause of TS 29.515 table 6.1.6.3-1.
std::optional<std::string>
refused_client(const Client* client, const std::string& kind, bool unknown_may, WallTime now);

// Has the subscriber agreed? `privacy`: LcsPrivacyData, or null when there is none. What would need
// a question on the phone, or a look at areas, counts as no.
bool subscriber_agrees(const nlohmann::json& privacy,
                       const std::string& client,
                       const nlohmann::json& request,
                       bool without_data,
                       WallTime now);

// The requests of each client in the last minute, in this GMLC.
class Pace {
public:
    using Clock = std::chrono::steady_clock;
    bool take(const std::string& client, std::size_t per_minute, Clock::time_point now);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, std::deque<Clock::time_point>> last_;
};

// A position that is not more exact than `finest_m`: its middle goes to a grid of that size, so
// that it does not give the exact one away, and the uncertainty still covers the phone.
void make_coarse(nlohmann::json& area, double finest_m);

} // namespace gmlc
