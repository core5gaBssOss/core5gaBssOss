#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/oauth2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

namespace amf {

// The contents of the NGAP element UE Radio Capability (TS 38.413 9.3.1.74), and the whole of UE
// Radio Capability for Paging (9.3.1.68), as the gNB has sent them.
struct RadioCapability {
    std::vector<std::uint8_t> all, for_paging;
    bool operator==(const RadioCapability&) const = default;
};

// ADR-0909: what is kept of a registered UE, TS 23.501 5.4.4.1 and 5.4.4.1a.
struct UeRadio {
    RadioCapability capability; // empty: the gNB has to ask the UE
    bool racs = false;          // the UE has said that it can use an ID
    std::string id;             // digits, tbcd_core::radio_capability_id; empty: none
    bool id_told = false;       // the UE knows it
};
nlohmann::json to_json(const UeRadio& radio);
UeRadio radio_from_json(const nlohmann::json& stored);

// The `radio_capability_ids` setting.
struct RadioCapabilitySettings {
    bool enabled = false;
    bool id_to_gnb = false; // gNBs get the ID in place of the capabilities
    std::chrono::milliseconds timeout{2000};
    std::size_t most = 0; // IDs kept here
};
tl::expected<RadioCapabilitySettings, std::string>
parse_radio_capability_ids(const nlohmann::json& setting);

// The UCMF (N55), Nucmf_UECapabilityManagement of TS 29.673 V19.2.0.
class RadioCapabilities {
public:
    RadioCapabilities(RadioCapabilitySettings settings,
                      std::string ucmf_base,
                      const std::string& nrf_base,
                      const std::string& amf_instance_id,
                      std::string notification_uri,
                      sbi_core::http2::TlsConfig tls);

    const RadioCapabilitySettings& settings() const { return settings_; }

    enum class Known { Yes, No, NobodySays };
    struct Resolved {
        Known known = Known::NobodySays;
        RadioCapability capability;
    };
    Resolved resolve(const std::string& id);
    // The ID for a UE of the model `tac`; empty when there is none for it now.
    std::string assign(const std::string& tac, const RadioCapability& capability);
    // Whether this model has to use the ID of its manufacturer.
    bool manufacturers_only(const std::string& tac);

    // An UcmfNotification. False when it is not one.
    bool notified(const nlohmann::json& notification);

private:
    void keep_subscribed(const std::stop_token& stop);
    std::chrono::seconds subscribe();
    void remember(const std::string& id, const RadioCapability& capability);
    tl::expected<sbi_core::http2::ClientResponse, std::string>
    ask(sbi_core::http2::ClientRequest request);

    const RadioCapabilitySettings settings_;
    const std::string ucmf_base_, notification_uri_;
    sbi_core::http2::Client client_;
    sbi_core::OAuth2Client oauth_;
    std::mutex mutex_;
    std::map<std::string, RadioCapability> known_;
    std::set<std::string> manufacturer_tacs_;
    std::string subscription_uri_; // of the thread only
    std::string no_subscription_;  // why, of that thread too
    std::jthread subscriber_;      // last: ends before what it uses
};

} // namespace amf
