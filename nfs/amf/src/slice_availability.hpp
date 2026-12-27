#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "nssai.hpp"

namespace amf {

// The `nssf_slices` setting.
struct NssfSlicesSettings {
    bool report_availability = false;
    std::chrono::seconds refresh{60}; // how often an unchanged report is sent again
    // ADR-0933: a UE that asks for a slice this AMF does not serve goes to one that does; and this
    // AMF takes such UEs of others.
    bool ask_at_registration = false;
};
tl::expected<NssfSlicesSettings, std::string> parse_nssf_slices(const nlohmann::json& setting);

// AmfSetId as TS 29.531 writes it: mcc-mnc-region-set.
std::string amf_set_name(std::string_view mcc,
                         std::string_view mnc,
                         std::uint8_t region_id,
                         std::uint16_t set_id);

// NssaiAvailabilityInfo (TS 29.531 6.2.6.2.2) of this AMF: for each tracking area the slices that
// both a base station there and this AMF have. `areas` are {"tai": Tai, "slices": [Snssai]}, one
// for each base station and area. nullopt when there is nothing to report.
std::optional<nlohmann::json> availability_info(const std::vector<nlohmann::json>& areas,
                                                const Nssai& supported,
                                                const std::string& amf_set);

// Tells the NSSF which slices this AMF serves in which tracking area, Nnssf_NSSAIAvailability of
// N22 (TS 23.501 5.15.8, TS 29.531 5.3.2.2 and 5.3.2.5, ADR-0932). It does so on its own thread:
// after a base station came or went, and again and again, as the NSSF may have started anew. The
// report is withdrawn when this ends.
class SliceAvailability {
public:
    using Info = std::function<std::optional<nlohmann::json>()>;

    SliceAvailability(const std::string& nssf_base,
                      const std::string& amf_instance_id,
                      std::chrono::seconds refresh,
                      Info info,
                      sbi_core::http2::TlsConfig tls);

    void changed();

private:
    void run(const std::stop_token& stop);
    bool report(const std::optional<nlohmann::json>& info);

    const std::string url_;
    const std::chrono::seconds refresh_;
    const Info info_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    bool changed_ = false;
    bool reported_ = false;
    std::jthread thread_; // last: ends before what it uses
};

} // namespace amf
