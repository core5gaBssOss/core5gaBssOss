#pragma once

// The messages of TS 24.257 V19.4.0 6.2 to 6.12 beside the registration (uae_info.hpp), made from
// and into the data types of TS 29.257 (ADR-0996).
//
// The specification types nearly every element as a string and says no more of its content. An
// element that stands for a structure of TS 29.257 has that structure's JSON here.

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "uae_info.hpp"

namespace uae::messages {

// To a drone. A policy that is nothing takes away what the drone has: only the UAS-id is sent
// (TS 23.255 7.7.2.1.2, 7.9.2.2, 7.11.2.2). `uas`: the drone's GPSI.
Element c2_configuration(const std::string& uas, const nlohmann::json& configure_data);
Element c2_switching(const std::string& server, const std::string& type);
Element multi_uss(const std::string& uas, const std::optional<nlohmann::json>& uss_change_policy);
Element uss_change(const std::string& uas, const nlohmann::json& uss_change_req);
Element daa_policy(const std::string& uas, const std::optional<nlohmann::json>& daa_policy);
Element daa_server_event(const std::string& uas, const nlohmann::json& daa_event);
Element flight_path(const std::string& uas, const std::optional<nlohmann::json>& config);
// `policies`: NTZPolicy of every configuration, for a drone has one set of zones.
Element no_transmit_zones(const std::string& uas,
                          const std::vector<nlohmann::json>& policies,
                          const std::string& name = "NTZ-configuration-info");
Element enforce_zone(const std::string& uas,
                     const std::optional<nlohmann::json>& policy,
                     const std::string& time);
Element host_dynamic_info(const std::string& subscription,
                          const nlohmann::json& host_location,
                          const nlohmann::json& uavs_info);
Element application_message(const std::string& from, const std::string& payload);

// What of an NTZPolicy the XML cannot carry; empty: nothing.
std::string cannot_carry(const nlohmann::json& ntz_policy);

// The <result> or <acknowledgement> in a drone's answer.
bool agreed(const std::string& document);

// C2CommMode in the words of 7.4 and back. For "network assisted" and "USS/UTM navigated" the XML
// does not say whether there are two links; `allowed` does.
std::string words_of(const std::string& c2_mode);
std::string c2_mode_of(const std::string& words, const nlohmann::json& allowed);
std::string switching_words(const std::string& type); // of C2CommModeSwitching

// From a drone, as the reports of TS 29.257. `place`: where this server knows it to be.
tl::expected<nlohmann::json, std::string> daa_event(const Element& client_event);
struct PathEvents {
    nlohmann::json uu = nlohmann::json::array(); // FlightPathMonEventInfo
    nlohmann::json pc5 = nlohmann::json::array();
};
PathEvents path_events(const Element& report, const nlohmann::json& place, const std::string& now);
tl::expected<nlohmann::json, std::string>
ntz_event(const Element& notification, const nlohmann::json& place, const std::string& now);

// TS 23.032 6.3.
int altitude_code(double metres);

} // namespace uae::messages
