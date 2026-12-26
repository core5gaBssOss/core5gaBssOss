#pragma once

// ADR-0913: what the EASDF does with a DNS message (TS 29.556 5.2.3): it finds the DNS context of
// the phone, the first rule that matches, and applies its actions. Sockets and HTTP are elsewhere.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "TS29556_Neasdf_BaselineDNSPattern.hpp"
#include "TS29556_Neasdf_DNSContext.hpp"
#include "dns.hpp"

namespace easdf {

using Clock = std::chrono::steady_clock;

struct Problem {
    int status = 400;
    std::string detail;
    std::string cause;
};

class Resolver {
public:
    using Reply = std::function<void(const Bytes&)>; // to the phone
    // The answer and the server that gave it; nullopt: none in time.
    using Answered = std::function<void(const std::optional<Bytes>&, const Bytes& server)>;
    struct Outside {
        // An empty list: the servers of the settings.
        std::function<void(const std::vector<Bytes>& servers, const Bytes& query, Answered)> ask;
        std::function<void(const std::string& context,
                           const std::string& uri,
                           const sbi_gen::DnsContextNotification&)>
            report;
    };
    struct Limits {
        std::size_t contexts = 100'000;
        std::size_t buffered = 32; // DNS messages of one context
        std::chrono::milliseconds buffer_time{2000};
        std::uint32_t answer_ttl = 60; // of an answer that the SMF makes, seconds
    };

    Resolver(Outside outside, Limits limits);
    ~Resolver();
    Resolver(const Resolver&) = delete;
    Resolver& operator=(const Resolver&) = delete;

    // The service operations. `data` is a DnsContextCreateData.
    tl::expected<std::string, Problem> create(const nlohmann::json& data);
    [[nodiscard]] std::optional<nlohmann::json> get(const std::string& id) const;
    std::optional<Problem> replace(const std::string& id, const nlohmann::json& data);
    bool remove(const std::string& id);
    [[nodiscard]] std::size_t contexts() const;

    // `path` begins with "/base-dns-patterns/". `data` is a BaseDnsPatternCreateData.
    tl::expected<bool, Problem> put_pattern(const std::string& path,
                                            const nlohmann::json& data); // true: new
    [[nodiscard]] std::optional<nlohmann::json> pattern(const std::string& path) const;
    bool remove_pattern(const std::string& path);

    // A DNS message of a phone.
    void query(const Bytes& from, const Bytes& packet, Reply reply);
    // Lets go what the SMF has not decided in time, as if no rule had matched.
    void tick(Clock::time_point now);

private:
    struct State;
    const std::shared_ptr<State> state_;
};

// 4 or 16 octets, or empty.
Bytes address_of(const std::string& text);
std::string text_of(const Bytes& address);

struct Network { // "10.45.0.0/16", or one address
    Bytes address;
    std::size_t length = 0;
    [[nodiscard]] bool has(const Bytes& other) const;
};
std::optional<Network> network_of(const std::string& text);

} // namespace easdf
