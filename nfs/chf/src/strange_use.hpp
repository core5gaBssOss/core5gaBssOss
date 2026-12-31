#pragma once

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "facts.hpp"
#include "nf_config/redis_router.hpp"

// ADR-1011: the use of a customer looks strange to the NWDAF, which only says so. Here is decided
// what follows, and only for a price with `refuseIf` on the fact "strange": it is stopped, the
// customer gets an SMS, and without an answer it goes on by itself after `hold_seconds`.
namespace chf {

struct StrangeUseSettings {
    bool enabled = false;
    std::chrono::seconds hold{3600};
    std::chrono::seconds quiet{86400}; // no second stop, counted from the first or the "it is me"
    std::string smsc_base_url;
    std::string answer_yes = "1"; // how an answer begins: "it is me"
    std::string answer_no = "2";  // "it is not me"
};
tl::expected<StrangeUseSettings, std::string> parse_strange_use(const nlohmann::json& setting);

class StrangeUse {
public:
    static constexpr const char* kSeen = "use-looks-strange"; // told by the NWDAF
    static constexpr const char* kFact = "strange";           // what a price asks for

    // Sends a text to a customer. False: it did not work, it is tried again.
    using Send = std::function<bool(const std::string& supi, const std::string& text)>;

    StrangeUse(StrangeUseSettings settings, Facts& facts, nf_config::RedisRouter redis, Send send)
        : settings_(std::move(settings)), facts_(facts), redis_(std::move(redis)),
          send_(std::move(send)) {}

    // The NWDAF says so. Stops the use, unless this customer was stopped or answered lately.
    void seen(const std::string& supi);
    // A charge of the customer was refused for it: once for each stop the customer is told.
    void refused(const std::string& supi, const std::string& message);

    enum class Answer { Resumed, Stopped, NotAsked, NotUnderstood };
    // "It is me": the use goes on now. "Not me": it stays stopped until the customer says "it is
    // me", 30 days at most (then the facts end).
    Answer answer(const std::string& supi, const std::string& text);

private:
    std::string key(const std::string& supi, const char* what);

    const StrangeUseSettings settings_;
    Facts& facts_;
    nf_config::RedisRouter redis_;
    const Send send_;
    sbi_core::BoundedWorker messages_{10000}; // last: its thread ends first
};

// `POST /smsc-admin/v1/messages` of our own SMSC.
StrangeUse::Send send_by_smsc(std::string smsc_base_url,
                              const std::string& nrf_base,
                              const std::string& nf_instance_id,
                              const sbi_core::http2::TlsConfig& tls);

} // namespace chf
