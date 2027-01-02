#pragma once

// ADR-0897: charging of northbound API calls on N44, Nchf_ConvergedCharging towards the CHF, by
// TS 32.254 clause 5.4. The customer is the AF, not the phone. Two of the three modes:
//
//   PEC  5.4.2.6, 5.4.2.7  the call is answered, or the notification sent, and then reported.
//   IEC  5.4.2.2, 5.4.2.4  the CHF is asked first; without its grant nothing happens.
//
// ECUR (5.4.2.3, 5.4.2.5) is not built.
//
// The NEF, and since ADR-0996 other servers with APIs for applications. TS 32.254 knows the SCEF,
// NEF and CCF only, so theirs are reported as those of a NEF, by the name of the server.

#include "sbi_core/charging_events.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>

namespace exposure_charging {

// The `exposure_charging` setting.
struct ExposureChargingSettings {
    bool enabled = false;
    std::string chf_base_url;
    bool ask_first = false;            // `mode`: "PEC", or "IEC" for true
    bool serve_without_answer = false; // `no_answer`, for IEC: "allow" for true, or "reject"
    std::int64_t rating_group = 0;     // 0: recorded without a price
    // Of an API that has its own, by API name; of its notifications alone with ":NOTIFICATION"
    // after it (ADR-1096).
    std::map<std::string, std::int64_t> rating_groups;
    std::set<std::string> apis; // API names, e.g. "3gpp-monitoring-event"; empty: all
    std::set<std::string> charge{"INVOCATION", "NOTIFICATION"}; // APIDirection of TS 32.291
    // ADR-1010: APIs of which only a notification with a result is charged, not the request and not
    // a notification that nothing was found. It is over `charge`.
    std::set<std::string> only_results;
    sbi_core::ChargingEventSettings sending;

    std::int64_t rating_group_of(const std::string& api, const std::string& direction) const;
};

tl::expected<ExposureChargingSettings, std::string>
parse_exposure_charging(const nlohmann::json& setting);

// The `application_functions` setting: the AF identifiers each API caller may use, by the NF
// instance ID in its access token. Empty: not checked.
using ApplicationFunctions = std::map<std::string, std::set<std::string>>;

tl::expected<ApplicationFunctions, std::string>
parse_application_functions(const nlohmann::json& setting);

// Whether the caller of `req` may use the AF identifier that it names, on `route`.
bool may_act_as(const ApplicationFunctions& functions,
                const sbi_core::http2::Request& req,
                const std::string& route);

struct ApiEvent {
    std::string af_id;
    std::string api;        // the API name: the first segment of its path
    std::string direction;  // APIDirection
    std::string operation;  // the HTTP method
    std::string resource;   // the path pattern
    bool has_result = true; // of a notification: false when it tells that there is none
    nlohmann::json user;    // the external identifiers of the phone or the group
    std::chrono::system_clock::time_point at = std::chrono::system_clock::now();
};

constexpr const char* kNefApis = "/3gpp-"; // TS 29.122, TS 29.522

// The invocation of a northbound API by `req`; nothing for a request on any other path. `apis`: how
// the paths of those APIs begin.
std::optional<ApiEvent> invocation_of(const sbi_core::http2::Request& req,
                                      const std::string& route,
                                      const std::string& apis = kNefApis);

// The Charging Data Request [Event] of TS 32.254 table 6.2a.1.2.1.1. `result` is the HTTP status
// of an event that is over (PEC), nothing before it (IEC). A failed one counts no unit.
nlohmann::json charging_request(const ApiEvent& event,
                                const std::string& nf_instance_id,
                                std::int64_t rating_group,
                                std::optional<int> result);

class ExposureCharging {
public:
    // `nf`: the name of the server, as in "nef".
    ExposureCharging(ExposureChargingSettings settings,
                     std::string nf,
                     std::string nf_instance_id,
                     const std::string& nrf_base,
                     sbi_core::http2::TlsConfig tls,
                     std::string apis = kNefApis);

    // For Server::set_interceptor.
    sbi_core::http2::Response on_request(const sbi_core::http2::Request& req,
                                         const std::string& route,
                                         const sbi_core::http2::Handler& handler);

    // Charges a notification to an AF. `deliver` sends it and returns the AF's HTTP status, 0
    // without an answer. False: the CHF did not grant it, so it was not sent.
    bool on_notification(const ApiEvent& event, const std::function<int()>& deliver);

private:
    bool is_charged(const ApiEvent& event) const;
    // The answer to an AF whose call is not granted; nothing when it goes on.
    std::optional<sbi_core::http2::Response> refused(const ApiEvent& event, const std::string& key);
    void report(const ApiEvent& event, const std::string& key, int result);

    const ExposureChargingSettings settings_;
    const std::string nf_;
    const std::string nf_instance_id_;
    const std::string apis_;
    sbi_core::ChargingEvents events_;
};

} // namespace exposure_charging
