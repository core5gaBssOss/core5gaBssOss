#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

// ADR-1015: background data transfer (TS 29.554 V19.2.0 4.2.2.2, 4.2.3.2). The operator says at
// which hours there is room and how much; the PCF offers such a time window with its rating group
// and keeps the chosen one in the UDR (TS 29.519 BdtData), which all PCFs read.
namespace pcf {

struct BackgroundDataSettings {
    struct Window {                          // each day
        std::chrono::minutes from{0}, to{0}; // after midnight, `to` can be on the next day
        std::int64_t rating_group = 0;
        std::uint64_t max_volume_bytes = 0;           // of all transfers in it
        std::string max_bit_rate_dl, max_bit_rate_ul; // empty: none is told
    };
    std::chrono::minutes utc_offset{0};
    std::size_t most_offers = 5;
    std::chrono::seconds look_every{30}; // at what the UDR has
    std::vector<Window> windows;         // none: nothing is offered
};
tl::expected<BackgroundDataSettings, std::string>
parse_background_data(const nlohmann::json& setting);

using SystemTime = std::chrono::system_clock::time_point;

// The windows with room for this request, the soonest first. `booked`: BdtData of the UDR.
tl::expected<std::vector<sbi_gen::TransferPolicy_Npcf_BDTPolicyControl>, std::string>
transfer_policies(const BackgroundDataSettings& settings,
                  const sbi_gen::BdtReqData& request,
                  const std::vector<nlohmann::json>& booked,
                  SystemTime now);

class BackgroundData {
public:
    struct Udr { // each false or empty when it does not answer
        std::function<std::optional<std::vector<nlohmann::json>>()> all;
        std::function<bool(const std::string& reference, const nlohmann::json& data)> put;
        std::function<bool(const std::string& reference)> remove;
        // BdtPolicyData of the application data: to whom a booking is applied (ADR-1016).
        std::function<std::optional<std::vector<nlohmann::json>>()> applied;
    };
    // `open`: a slice, a SUPI or a group has a window until then; no time: not any more. May be
    // empty.
    using Open = std::function<void(const std::string& whose, std::optional<SystemTime> until)>;

    BackgroundData(BackgroundDataSettings settings, Udr udr, Open open);
    ~BackgroundData();
    BackgroundData(const BackgroundData&) = delete;
    BackgroundData& operator=(const BackgroundData&) = delete;

    enum class Wrong { NoRoom, NoUdr, Request, NotOffered };
    struct Failure {
        Wrong wrong;
        std::string why;
    };
    bool offers() const { return !settings_.windows.empty(); }
    // Puts what is offered into `policy`; one offer alone is booked at once.
    tl::expected<void, Failure> decide(sbi_gen::BdtPolicy& policy, const std::string& reference);
    // The choice of the application; 0: none of them.
    tl::expected<void, Failure> select(sbi_gen::BdtPolicy& policy, std::int64_t choice);

private:
    tl::expected<void, Failure> book(const sbi_gen::BdtPolicy& policy);
    void run();

    const BackgroundDataSettings settings_;
    const Udr udr_;
    const Open open_;
    std::mutex booking_; // so that two requests do not get the same room
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping_ = false, look_ = false;
    std::map<std::string, SystemTime> told_; // of the thread
    std::thread thread_;
};

} // namespace pcf
