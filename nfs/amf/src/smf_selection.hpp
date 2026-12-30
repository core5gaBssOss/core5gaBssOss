#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace amf {

// SMF selection, non-roaming (TS 23.502 4.3.2.2.3.2, ADR-0870): the NSSF names the NRF of the slice
// (Nnssf_NSSelection_Get, TS 29.531 5.2.2.2.3), and that NRF the SMFs that serve the S-NSSAI and
// DNN (Nnrf_NFDiscovery, TS 29.510 5.3.2.2). Safe to call from several threads.
class SmfSelector {
public:
    struct Settings {
        std::string nrf_base;
        std::string nssf_base; // empty: this AMF's own NRF is asked at once (steps 3 and 4 only)
        std::string amf_instance_id;
    };

    // Why no SMF was found, as the 5GMM cause the UE gets (TS 24.501 5.4.5.3.1 case e).
    enum class Refusal : std::uint8_t {
        UasServicesNotAllowed = 79,
        PayloadNotForwarded = 90,
        DnnNotSupportedInSlice = 91,
    };

    SmfSelector(Settings settings, sbi_core::http2::TlsConfig tls)
        : settings_(std::move(settings)), client_(std::move(tls)) {}

    // The apiRoots of the SMFs, the one to use first in front.
    struct Selected {
        std::vector<std::string> smfs;
        // Not empty (ADR-0922, TS 23.501 5.34.3): no SMF of the DNN serves the UE's tracking area.
        // `smfs` are then the I-SMFs, which serve it, and these the SMFs of the DNN behind them.
        std::vector<std::string> anchors;
    };
    // `tai` is a Tai or null.
    tl::expected<Selected, Refusal>
    select(const nlohmann::json& snssai, const std::string& dnn, const nlohmann::json& tai);

    const std::string& amf_instance_id() const { return settings_.amf_instance_id; }

    // An SMF of an answer did not respond: ask the NRF again next time.
    void forget();

private:
    struct Cached {
        Selected smfs;
        std::chrono::steady_clock::time_point until;
    };

    tl::expected<nlohmann::json, long> get(const std::string& url);
    tl::expected<nlohmann::json, long>
    discover(const std::string& nrf_disc, const nlohmann::json& snssai, const std::string& query);

    const Settings settings_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::map<std::string, Cached> cache_;
};

// The apiRoots of a SearchResult's SMFs that are REGISTERED and offer nsmf-pdusession, by the
// profile's priority (lower first), then load. A service without an address uses the profile's.
std::vector<std::string> smf_api_roots(const nlohmann::json& search_result);

} // namespace amf
