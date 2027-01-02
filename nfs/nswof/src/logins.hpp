#pragma once

// ADR-0912: 5G NSWO, TS 33.501 annex S.3.2. The NSWOF carries EAP between a WLAN access network and
// the AUSF (N60); it never sees the subscriber's identity in clear.

#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "mns_core/live.hpp"
#include "swa.hpp"

namespace nswof {

using Clock = std::chrono::steady_clock;

struct Plmn {
    std::string mcc;
    std::string mnc;
};

// The SUCI of the NAI for 5G NSWO (TS 23.003 28.7.12, 28.7.3; decorated: 28.7.9.2) as the SBI
// writes it (TS 23.003 28.7.3 with TS 29.571). An IMSI of one of `home` only.
std::optional<std::string> suci_of(const std::string& nai, const std::vector<Plmn>& home);

// Nausf_UEAuthentication as far as the NSWOF needs it.
class Ausf {
public:
    enum class Error { Rejected, Unavailable };
    struct Step {
        std::string session; // where the next EAP response goes; empty: it is over
        Bytes eap;
        Bytes msk; // when the UE is authenticated
    };
    virtual ~Ausf() = default;
    virtual tl::expected<Step, Error> begin(const std::string& suci) = 0;
    virtual tl::expected<Step, Error> go_on(const std::string& session, const Bytes& eap) = 0;
};

// Thread-safe. A login is in one request at a time.
class Logins {
public:
    struct Config {
        std::vector<Plmn> home;
        std::chrono::seconds login_time{30};
        std::size_t most_logins = 10'000;
        std::uint32_t session_seconds = 0;
    };

    Logins(Config config, Ausf& ausf) : config_(std::move(config)), ausf_(ausf) {}

    // `peer`: the Diameter identity of the access network; Session-Ids of others do not count.
    EapAnswer handle(const std::string& peer, const EapRequest& request, Clock::time_point now);

    // From the next message on; a login that is under way keeps its time.
    void set(Config config) { config_.set(std::move(config)); }

    [[nodiscard]] std::size_t open() const;

private:
    struct Login {
        std::string session;
        std::string user_name;
        Clock::time_point expires;
    };
    using Key = std::pair<std::string, std::string>; // peer, Session-Id

    bool keep(const Key& key, Login login, Clock::time_point now);

    mns::Live<Config> config_;
    Ausf& ausf_;
    mutable std::mutex mutex_;
    std::map<Key, Login> logins_;
};

} // namespace nswof
