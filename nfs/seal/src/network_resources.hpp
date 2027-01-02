#pragma once

#include <chrono>
#include <cstddef>
#include <string>
#include <thread>

#include "background.hpp"
#include "measurements.hpp"
#include "nef_client.hpp"
#include "nf_config/state_map.hpp"
#include "quality.hpp"
#include "standing.hpp"

namespace seal {

// The network resource management server of TS 23.434: what it has standing at the NEF.
class NetworkResources {
public:
    struct Settings {
        NefClient::Settings nef;
        std::string callback_base; // for the notifications of the NEF
        std::size_t most = 0;      // of each kind
        std::chrono::seconds longest{0};
        Qualities qualities;
        Costs costs;
        std::chrono::seconds measure_every{60};
    };
    struct Kept {
        nf_config::StateMap& quality;
        nf_config::StateMap& background;
        nf_config::StateMap& monitoring;
    };
    static constexpr const char* kQosNews = "/qos";
    static constexpr const char* kMeasureNews = "/measurements"; // and a GPSI

    // Throws when `kept` cannot be read.
    NetworkResources(const Settings& settings,
                     Kept kept,
                     const Standing::Services& services,
                     const Groups& groups,
                     Mailbox::Deliver deliver,
                     const sbi_core::http2::TlsConfig& tls);

    Standing& quality() { return quality_; }
    Standing& background() { return background_; }
    Standing& monitoring() { return monitoring_; }
    Monitor& monitor() { return monitor_; }

    // An AnalyticsEventNotification of the NEF about a phone.
    void measured(const std::string& gpsi, const nlohmann::json& notification);
    void look_soon(); // groups or users are others than before

private:
    NefQuality quality_orders_;
    UserQuality quality_kind_;
    Standing quality_;
    NefBackground background_orders_;
    BackgroundData background_kind_;
    Standing background_;
    NefMeasures measure_orders_;
    Watching measure_kind_;
    Measures measures_;
    Standing monitoring_;
    Monitor monitor_;
    std::jthread reporting_; // last: it uses the others
};

} // namespace seal
