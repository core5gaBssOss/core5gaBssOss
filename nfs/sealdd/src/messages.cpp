#include "messages.hpp"

#include <algorithm>
#include <charconv>

namespace sealdd {

namespace {

constexpr const char* kNameSpace = "urn:3gpp:ns:sealDataDeliveryInfo:1.0"; // 8.4.2
constexpr const char* kRoot = "data-delivery-info";
constexpr const char* kExtension = "anyExt";

template <typename Number> std::optional<Number> number(const std::string& text) {
    Number out{};
    const auto* end = text.data() + text.size();
    const auto [stopped, error] = std::from_chars(text.data(), end, out);
    return error == std::errc{} && stopped == end ? std::optional(out) : std::nullopt;
}

} // namespace

std::optional<Element> read_message(const std::string& document) {
    auto root = ue_tracking::read_xml(document, kNameSpace);
    if (!root || root->name != kRoot || root->children.empty()) {
        return std::nullopt;
    }
    auto first = std::move(root->children.front());
    if (first.name == kExtension) {
        if (first.children.empty()) {
            return std::nullopt;
        }
        return std::move(first.children.front());
    }
    return first;
}

std::string write_message(Element message, bool in_extension) {
    if (in_extension) {
        message = Element{.name = kExtension, .children = {std::move(message)}};
    }
    return ue_tracking::write_xml(Element{.name = kRoot, .children = {std::move(message)}},
                                  kNameSpace);
}

std::optional<Establishment> parse_establishment(const Element& message) {
    Establishment out;
    const auto flow = number<std::uint16_t>(message.value("sealdd-flow-id"));
    out.endpoint = message.value("endpoint-id");
    out.service = message.value("VAL-service-id");
    if (!flow || *flow == 0 || out.endpoint.empty() || message.value("requestor-id").empty()) {
        return std::nullopt;
    }
    out.flow = *flow;
    if (const auto text = message.value("sealdd-communication-lifetime"); !text.empty()) {
        const auto lifetime = number<std::uint32_t>(text);
        if (!lifetime || *lifetime == 0) {
            return std::nullopt;
        }
        out.lifetime_ms = *lifetime;
    }
    if (const auto* traffic = message.child("traffic-descriptor-info"); traffic != nullptr) {
        auto protocol = traffic->value("transport-layer-protocol");
        std::ranges::transform(protocol, protocol.begin(), [](unsigned char c) {
            return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : static_cast<char>(c);
        });
        if (!protocol.empty() && protocol != "TCP" && protocol != "UDP") {
            return std::nullopt;
        }
        out.tcp = protocol == "TCP";
    }
    return out;
}

std::optional<Endpoint> parse_endpoint(const std::string& text) {
    const auto colon = text.rfind(':');
    if (colon == std::string::npos || colon == 0) {
        return std::nullopt;
    }
    Endpoint out{.host = text.substr(0, colon)};
    if (out.host.starts_with("[") && out.host.ends_with("]")) {
        out.host = out.host.substr(1, out.host.size() - 2);
    } else if (out.host.find_first_of(":/") != std::string::npos) {
        return std::nullopt;
    }
    const auto port = number<std::uint16_t>(text.substr(colon + 1));
    if (!port || *port == 0 || out.host.empty()) {
        return std::nullopt;
    }
    out.port = *port;
    return out;
}

Element result(const std::string& name, const std::string& cause) {
    Element result{
        .name = "result",
        .children = {{.name = "operation-result", .text = cause.empty() ? "success" : "failure"}}};
    if (!cause.empty()) {
        result.children.push_back({.name = "cause", .text = cause});
    }
    return {.name = name, .children = {std::move(result)}};
}

Element descriptor(const std::string& address, std::uint16_t port, bool tcp) {
    return {.name = "traffic-descriptor-info",
            .children = {{.name = "user-plane-address", .text = address},
                         {.name = "port-number", .text = std::to_string(port)},
                         {.name = "transport-layer-protocol", .text = tcp ? "TCP" : "UDP"}}};
}

std::vector<Measured> parse_measured(const Element& message) {
    std::vector<Measured> out;
    for (const auto& list : message.children) {
        if (list.name != "measurement-requirement-notify-list") {
            continue;
        }
        // The schema has the values in the list itself, one measurement for each list.
        Measured one{.what = list.value("measurement-id"),
                     .average = number<std::int64_t>(list.value("average-measurement-value")),
                     .least = number<std::int64_t>(list.value("minimum-measurement-value")),
                     .most = number<std::int64_t>(list.value("maximum-measurement-value")),
                     .deviation =
                         number<std::int64_t>(list.value("standard-deviation-measurement-value"))};
        for (auto* value : {&one.average, &one.least, &one.most, &one.deviation}) {
            if (*value && **value < 0) {
                value->reset();
            }
        }
        if (one.average || one.least || one.most) {
            out.push_back(std::move(one));
        }
    }
    return out;
}

} // namespace sealdd
