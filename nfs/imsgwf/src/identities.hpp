#pragma once

// ADR-0841: the IMSI of a served user, from the HSS: Nhss_imsSDM Private Identities Retrieval
// (TS 29.562 V19.6.0 5.3.2.2.2.3, GET /{imsUeId}/identities/private-identities of
// TS29562_Nhss_imsSDM.yaml, specs/5G_APIs-REL-19). The CHF finds the subscriber's account by
// IMSI (Subscription-Id END_USER_IMSI).
//
// DISCLOSED: answers are kept `ttl` and not refreshed by an Nhss_imsSDM subscription.

#include "sbi_core/http2_client.hpp"

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace imsgwf {

class Identities {
public:
    virtual ~Identities() = default;
    // nullopt: the HSS does not know the user, has no IMSI for it, or did not answer.
    virtual std::optional<std::string> imsi_of(const std::string& impu) = 0;
};

class HssIdentities : public Identities {
public:
    using Clock = std::chrono::steady_clock;
    struct Config {
        std::string hss_base; // {apiRoot} of the HSS
        std::chrono::seconds ttl{300};
        std::size_t max_entries = 100'000;
    };
    HssIdentities(sbi_core::http2::TlsConfig tls,
                  Config config,
                  std::function<Clock::time_point()> now = Clock::now);
    std::optional<std::string> imsi_of(const std::string& impu) override;

private:
    sbi_core::http2::Client client_;
    Config config_;
    std::function<Clock::time_point()> now_;
    std::mutex mutex_;
    std::map<std::string, std::pair<std::string, Clock::time_point>> cache_;
};

// The IMSI in a PrivateIdentities body, if it lists one.
std::optional<std::string> imsi_in(const std::string& body);

} // namespace imsgwf
