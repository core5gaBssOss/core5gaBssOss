#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>

#include "events.hpp"
#include "place_history.hpp"
#include "place_reports.hpp"
#include "places.hpp"
#include "ue_tracking/tracker.hpp"
#include "val_services.hpp"

namespace seal {

// ADR-1090: knows where the phones are that somebody wants to hear of. It asks the NEF, which asks
// for the customer's consent, and it follows nobody else.
class PlaceService {
public:
    struct Settings {
        std::string nef_base, nrf_base, instance_id;
        std::string callback_base; // of the reports of the NEF, before the GPSI
    };
    using Services = std::function<std::shared_ptr<const ValServices>()>;

    // Throws when `followed` cannot be read.
    PlaceService(const Settings& settings,
                 const sbi_core::http2::TlsConfig& tls,
                 nf_config::StateMap& followed,
                 const Cells& cells,
                 PlaceBook& book,
                 Services services,
                 Events& events,
                 PlaceReports& reports,
                 PlaceHistory& history);

    // Somebody wants to hear of other phones than before.
    void look_soon();
    // MonitoringNotification, TS 29.122. False: nobody follows this phone.
    bool notified(const std::string& gpsi, const nlohmann::json& notification);

    // array(LMInformation), TS 29.549 7.1.2: the users of the caller's services within `range`
    // metres of `areas`, array(LocationArea5G). Only services with `follow_places` can be asked.
    tl::expected<nlohmann::json, Refusal>
    near(const std::string& caller, const nlohmann::json& areas, double range) const;

    std::optional<ue_tracking::Coordinates> coordinates(const nlohmann::json& location) const {
        return ue_tracking::coordinates_of(location, cells_);
    }

private:
    void moved(const std::string& gpsi);
    std::set<std::string> wanted() const;
    void follow(const std::stop_token& stop);
    void compare(const std::stop_token& stop);

    const Cells& cells_;
    PlaceBook& book_;
    const Services services_;
    Events& events_;
    PlaceReports& reports_;
    PlaceHistory& history_;
    sbi_core::http2::Client client_; // of the following thread
    ue_tracking::Tracker tracker_;
    std::mutex waking_;
    std::condition_variable_any wake_;
    bool look_ = true;
    bool compare_ = true;
    std::jthread following_, comparing_; // last: they use the others
};

} // namespace seal
