#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

// ADR-0939: session management congestion control (TS 23.501 V19.8.0 5.19.7.3, 5.19.7.4). The
// operator says how many new PDU sessions a minute a DNN, a slice, or a DNN on a slice may have at
// this SMF. A request above that is refused with a back-off time, which the phone keeps to.
namespace smf::congestion {

// GPRS timer 3 (TS 24.501 9.11.2.5): the shortest time that is not shorter than asked for.
struct BackOff {
    std::uint8_t octet = 0;
    std::chrono::seconds time{0}; // the one that the octet means
};
inline constexpr std::chrono::seconds kLongest = std::chrono::hours(310);
BackOff back_off(std::chrono::seconds wanted);

// One item of config/smf.json `congestion_control`.
struct Limit {
    std::string dnn;             // empty: any
    nlohmann::json snssai;       // null: any
    int requests_per_minute = 0; // 0: none
    std::chrono::seconds shortest{0};
    std::chrono::seconds longest{0};
};
tl::expected<std::vector<Limit>, std::string> parse_limits(const nlohmann::json& config);

struct Refusal {
    std::uint8_t sm_cause = 0; // TS 24.501 9.11.4.2: 26, 67 or 69
    BackOff back_off;
    bool by_slice = false; // S-NSSAI based, otherwise DNN based
    const char* error() const { return by_slice ? "S_NSSAI_CONGESTION" : "DNN_CONGESTION"; }
    const char* type() const { return by_slice ? "SNSSAI_CC" : "DNN_CC"; } // AppliedSmccType
};

class Control {
public:
    using Clock = std::chrono::steady_clock;
    // `pick(a, b)`: a random number from a to b. The phones must not all come back at once.
    using Pick = std::function<std::int64_t(std::int64_t, std::int64_t)>;
    explicit Control(std::vector<Limit> limits, Pick pick = {});

    // Counts the request, or says how to refuse it. Refused ones do not count.
    std::optional<Refusal>
    ask(const std::string& dnn, const nlohmann::json& snssai, Clock::time_point now);

    // Other limits from now on (ADR-1036). For the DNN and slice of a limit before, the sessions of
    // this minute count on.
    void take(std::vector<Limit> limits);

private:
    struct Watched {
        Limit limit;
        Clock::time_point since{};
        int requests = 0;
    };
    std::mutex mutex_;
    std::vector<Watched> watched_;
    Pick pick_;
};

} // namespace smf::congestion
