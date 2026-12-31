#pragma once

// The XML between a vehicle (its VAE client) and this server on V1-AE, TS 24.486 V19.0.0 8: the
// document, the registration and what is made from the data of TS 29.486 V19.5.0 (ADR-0997).

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "ue_tracking/positions.hpp"
#include "ue_tracking/xml_element.hpp"

namespace vae {

inline constexpr const char* kVaeInfoType = "application/vnd.3gpp.vae-info+xml"; // 8.6

using ue_tracking::Element;

// The one message in the document; of several the first. Nothing: it is none of this link.
std::optional<Element> read_message(const std::string& document);
std::string write_message(Element message);

Element leaf(std::string name, std::string text);
Element identity(std::string name, const std::string& id); // contentType of the schema
// Of a string or a contentType; empty: not there.
std::string id_in(const Element& message, std::string_view name);
std::set<std::string> ids_in(const Element& message, std::string_view name);

// The <result> or <acknowledgement> in a vehicle's answer.
bool agreed(const std::string& document);

// Where a vehicle wants its messages (<reception-uri>).
struct Reception {
    std::string address;
    unsigned short port = 443;
    std::string path = "/";
};
// Nothing: no https URI with an IP address.
std::optional<Reception> parse_reception(const std::string& uri);

// What the operator gives for PC5 communication of a V2X service (`pc5_parameters`).
struct Pc5Parameters {
    std::vector<std::string> plmns;            // MCC and MNC
    std::vector<std::string> layer2_ids;       // DestinationLayer2ID
    std::vector<std::string> radio_parameters; // SL-V2X-Preconfiguration
    std::vector<ue_tracking::Coordinates> area;
    bool not_served_by_eutran = false;
    std::string provisioning_policies; // TS 24.588 5.3
    std::chrono::hours valid{24};
};

namespace messages {

// `target`: groupId, serviceId or ueId of TS 29.486.
Element delivery(const nlohmann::json& target,
                 const std::string& ue,
                 const std::string& service,
                 const std::string& geo_id,
                 const std::string& payload,
                 const std::string& report_to); // empty: no report
Element group(const nlohmann::json& configuration, unsigned layer2_group_id);
Element session(const std::string& ue, const std::string& service, const std::string& id);
Element session_change(const std::string& id, const nlohmann::json& app_qos);
Element session_end(const std::string& id);
Element qos(const nlohmann::json& app_qos); // <V2X-application-QoS-requirements>
// `configuration` null: it is taken away.
Element v2v(const std::string& server,
            const nlohmann::json& target,
            const nlohmann::json* configuration,
            const std::vector<std::string>& relays,
            const std::string& policies);
Element pc5_status(const std::string& server, const std::string& service);
Element pc5_parameters(const std::string& ue,
                       const std::string& service,
                       const Pc5Parameters& parameters,
                       const std::vector<std::string>& plmns,
                       std::chrono::system_clock::time_point now);
Element v2p(const std::string& server, const nlohmann::json& provisioning);

} // namespace messages

} // namespace vae
