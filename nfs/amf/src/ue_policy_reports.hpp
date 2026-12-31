#pragma once

// ADR-0998, TS 23.502 4.2.4.3 and TS 29.525 4.2.3.1: a PCF that could not reach a UE asks the AMF
// to say when the UE connects (CON_STATE_CH), and sends its policy then.

#include "sbi_core/bounded_worker.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <mutex>
#include <string>
#include <unordered_map>

namespace amf {

// Whether a PolicyAssociation or PolicyUpdate asks for the connection state; `before` when it says
// nothing about triggers.
bool wants_connection_state(const nlohmann::json& policy, bool before);

// Of the UE's "registration" in its context: its PCF wants that. For after a restart.
constexpr const char* kWantsConnectionState = "uePolicyWantsConnectionState";

class UePolicyReports {
public:
    UePolicyReports(std::string pcf_base,
                    const std::string& nrf_base,
                    const std::string& amf_instance_id,
                    const sbi_core::http2::TlsConfig& tls);

    // The PCF of `association` wants to hear of the connection of `supi`, or no longer.
    void set(const std::string& supi, const std::string& association, bool wanted);
    // The UE has or loses its connection. Tells its PCF, when that wants it; does not wait.
    void connection(const std::string& supi, bool connected);

private:
    void report(const std::string& supi, const std::string& association, bool connected);

    const std::string pcf_base_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
    std::mutex mutex_;
    std::unordered_map<std::string, std::string> wanted_; // SUPI -> association
    sbi_core::BoundedWorker worker_;                      // last: it uses the others
};

} // namespace amf
