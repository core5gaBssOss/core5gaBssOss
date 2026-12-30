#include "vae_info.hpp"

#include "sbi_core/datetime.hpp"

#include <boost/asio/ip/address.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <utility>

#include "ue_tracking/areas.hpp"

namespace vae {

using nlohmann::json;

namespace {

constexpr std::string_view kNamespace = "urn:3gpp:ns:vaeInfo:1.0";

bool same(std::string_view a, std::string_view b) {
    const Element one{.name = "", .children = {{.name = std::string(a)}}};
    return one.child(b) != nullptr;
}

std::string text_of(const Element& element) {
    return element.children.empty() ? element.text : element.children.front().text;
}

bool said_yes(const Element& element) {
    for (const auto& child : element.children) {
        if (same(child.name, "result") || same(child.name, "acknowledgement")) {
            // "Sucess" is the value in the schema of <V2P-schedule-config-rsp>, "accept" the one in
            // the procedures.
            const auto text = text_of(child);
            return std::ranges::any_of(
                std::initializer_list<const char*>{"success", "Success", "Sucess", "accept", "yes"},
                [&](const char* good) { return text == good; });
        }
    }
    return false;
}

void address(Element& to, const json& target) { // the group or the service
    if (target.contains("groupId")) {
        to.children.push_back(leaf("v2x-group-id", target.at("groupId").get<std::string>()));
    }
    if (target.contains("serviceId")) {
        to.children.push_back(leaf("v2x-service-id", target.at("serviceId").get<std::string>()));
    }
}

} // namespace

std::optional<Element> read_message(const std::string& document) {
    auto root = ue_tracking::read_xml(document, kNamespace);
    // <vae-info> in the schema (8.4.2), <VAE-info> in the procedures (clause 6).
    if (!root.has_value() || (root->name != "vae-info" && root->name != "VAE-info") ||
        root->children.empty()) {
        return std::nullopt;
    }
    return std::move(root->children.front());
}

std::string write_message(Element message) {
    return ue_tracking::write_xml({.name = "vae-info", .children = {std::move(message)}},
                                  kNamespace);
}

Element leaf(std::string name, std::string text) {
    return {.name = std::move(name), .text = std::move(text)};
}

Element identity(std::string name, const std::string& id) {
    return {.name = std::move(name), .children = {leaf("vaeString", id)}};
}

std::string id_in(const Element& message, std::string_view name) {
    const auto* child = message.child(name);
    return child == nullptr ? std::string{} : text_of(*child);
}

std::set<std::string> ids_in(const Element& message, std::string_view name) {
    std::set<std::string> out;
    for (const auto& child : message.children) {
        if (same(child.name, name)) {
            out.insert(text_of(child));
        }
    }
    out.erase("");
    return out;
}

bool agreed(const std::string& document) {
    const auto message = read_message(document);
    return message.has_value() && said_yes(*message);
}

std::optional<Reception> parse_reception(const std::string& uri) {
    constexpr std::string_view kScheme = "https://";
    if (!uri.starts_with(kScheme) || uri.size() > 1000 ||
        std::ranges::any_of(uri, [](unsigned char c) { return c <= ' ' || c >= 127; })) {
        return std::nullopt;
    }
    const auto rest = uri.substr(kScheme.size());
    const auto slash = rest.find('/');
    auto host = rest.substr(0, slash);
    Reception out;
    if (slash != std::string::npos) {
        out.path = rest.substr(slash);
    }
    const auto colon = host.rfind(':');
    if (colon != std::string::npos && host.find(']', colon) == std::string::npos) {
        const auto digits = host.substr(colon + 1);
        const auto [end, error] =
            std::from_chars(digits.data(), digits.data() + digits.size(), out.port);
        if (error != std::errc() || end != digits.data() + digits.size() || out.port == 0) {
            return std::nullopt;
        }
        host.resize(colon);
    }
    if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
        host = host.substr(1, host.size() - 2);
    }
    boost::system::error_code wrong;
    const auto ip = boost::asio::ip::make_address(host, wrong);
    if (wrong) {
        return std::nullopt;
    }
    out.address = ip.to_string();
    return out;
}

namespace messages {

Element delivery(const json& target,
                 const std::string& ue,
                 const std::string& service,
                 const std::string& geo_id,
                 const std::string& payload,
                 const std::string& report_to) {
    Element out{.name = "message-info"};
    out.children.push_back(target.contains("groupId")
                               ? identity("v2x-group-id", target.at("groupId").get<std::string>())
                               : identity("v2x-ue-id", ue));
    out.children.push_back(leaf("payload", payload)); // in Base64, as in TS 29.486
    out.children.push_back(leaf("v2x-service-id", service));
    if (!geo_id.empty()) {
        out.children.push_back(identity("geo-id", geo_id));
    }
    if (!report_to.empty()) {
        out.children.push_back(leaf("message-reception-ind", "true"));
        out.children.push_back(leaf("message-reception-uri", report_to));
    }
    return out;
}

Element group(const json& configuration, unsigned layer2_group_id) {
    char hex[7];
    std::snprintf(hex, sizeof hex, "%06X", layer2_group_id & 0xFFFFFFU);
    return {.name = "layer2-group-id-mapping",
            .children = {
                {.name = "dynamic-group-info",
                 .children =
                     {identity("dynamic-group-id", configuration.at("groupId").get<std::string>()),
                      identity("group-leader-id", configuration.at("leaderId").get<std::string>()),
                      leaf("group-definition", configuration.at("definition").get<std::string>())}},
                identity("prose-layer2-group-id", hex),
            }};
}

Element session(const std::string& ue, const std::string& service, const std::string& id) {
    return {.name = "session-oriented-service-info",
            .children = {identity("vae-client-id", ue),
                         leaf("v2x-service-id", service),
                         leaf("session-id", id),
                         leaf("reporting-configuration", "event based")}};
}

Element qos(const json& app_qos) {
    Element out{.name = "V2X-application-QoS-requirements"};
    if (const auto rate = app_qos.value("packetErrorRate", std::string{}); rate.size() == 4) {
        // "4E-6": what is not lost, in percent.
        const double lost = (rate[0] - '0') * std::pow(10.0, -(rate[3] - '0'));
        char percent[32];
        std::snprintf(percent, sizeof percent, "%.10g", 100.0 * (1.0 - lost));
        out.children.push_back(leaf("reliability", percent));
    }
    if (app_qos.contains("packetDelayBudget")) { // ms there, microseconds here
        out.children.push_back(leaf(
            "delay", std::to_string(app_qos.at("packetDelayBudget").get<std::int64_t>() * 1000)));
    }
    return out;
}

Element session_change(const std::string& id, const json& app_qos) {
    Element out{.name = "session-oriented-change-info", .children = {leaf("session-id", id)}};
    if (auto wanted = qos(app_qos); !wanted.children.empty()) {
        out.children.push_back(std::move(wanted));
    }
    return out;
}

Element session_end(const std::string& id) {
    return {.name = "session-oriented-termination-info", .children = {leaf("session-id", id)}};
}

Element v2v(const std::string& server,
            const json& target,
            const json* configuration,
            const std::vector<std::string>& relays,
            const std::string& policies) {
    // The procedures have a "/" in this name, which XML has not.
    Element out{.name = "v2x-groupcast-broadcast-configuration-info",
                .children = {leaf("v2x-server-id", server)}};
    address(out, target);
    if (configuration == nullptr) {
        return out;
    }
    if (!policies.empty()) {
        out.children.push_back(leaf("PC5-provisioning-policies", policies));
    } else if (configuration->contains("appQosReq")) {
        out.children.push_back(
            leaf("PC5-provisioning-policies", configuration->at("appQosReq").dump()));
    }
    if (!relays.empty()) {
        Element list{.name = "relay-V2X-ue-id-list"};
        for (const auto& relay : relays) {
            list.children.push_back(identity("v2x-ue-id", relay));
        }
        out.children.push_back(std::move(list));
    }
    return out;
}

Element pc5_status(const std::string& server, const std::string& service) {
    return {
        .name = "PC5-provisioning-status-info",
        .children = {identity("vae-server-id", server),
                     leaf("v2x-service-id", service),
                     {.name = "PC5-provisioning-status-report-configuration",
                      .children = {leaf("configuration-reporting-PC5-policy-status", "once")}}}};
}

Element pc5_parameters(const std::string& ue,
                       const std::string& service,
                       const Pc5Parameters& parameters,
                       const std::vector<std::string>& plmns,
                       std::chrono::system_clock::time_point now) {
    Element data{
        .name = "pc5-parameters-configuration-data",
        .children = {leaf("expiration-time", sbi_core::format_rfc3339(now + parameters.valid))}};
    Element list{.name = "plmn-list"};
    for (const auto& plmn : plmns) {
        list.children.push_back(identity("plmn-id", plmn));
    }
    data.children.push_back(std::move(list));
    data.children.push_back(leaf("authorized-when-not-served-by-E-UTRAN",
                                 parameters.not_served_by_eutran ? "true" : "false"));
    Element radio{.name = "radio-parameters"};
    for (const auto& content : parameters.radio_parameters) {
        radio.children.push_back(leaf("radio-parameters-content", content));
    }
    Element area{.name = "geographical-area"};
    if (!parameters.area.empty()) {
        Element polygon{.name = "polygon-area"};
        for (const auto& corner : parameters.area) {
            const auto coded = [](const char* name, int value) {
                return Element{.name = name,
                               .children = {leaf("threebytes", std::to_string(value))}};
            };
            polygon.children.push_back(
                {.name = "corner",
                 .children = {coded("longitude", ue_tracking::longitude_code(corner.longitude)),
                              coded("latitude", ue_tracking::latitude_code(corner.latitude))}});
        }
        area.children.push_back(std::move(polygon));
    }
    radio.children.push_back(std::move(area));
    data.children.push_back(std::move(radio));
    Element services{.name = "v2x-service-ids-list",
                     .children = {identity("v2x-service-id", service)}};
    for (const auto& id : parameters.layer2_ids) {
        services.children.push_back(identity("layer2-id", id));
    }
    data.children.push_back(std::move(services));
    return {.name = "set-pc5-parameters-info",
            .children = {identity("v2x-ue-id", ue), std::move(data)}};
}

Element v2p(const std::string& server, const json& provisioning) {
    Element out{.name = "V2P-schedule-config-req", .children = {leaf("v2x-server-id", server)}};
    address(out, provisioning);
    Element pattern{.name = "traffic-communication-pattern"};
    const auto& wanted = provisioning.at("trafficPattern");
    // What one sends another receives, so all listen and send in the same windows.
    for (const char* direction : {"tx-schedule", "rx-schedule"}) {
        for (const auto& window : wanted.at("timeWindows")) {
            pattern.children.push_back(leaf(direction, window.at("startTime").get<std::string>()));
        }
    }
    out.children.push_back(std::move(pattern));
    out.children.push_back(leaf("V2P-QoS-requirements", provisioning.at("v2pQosReqs").dump()));
    return out;
}

} // namespace messages

} // namespace vae
