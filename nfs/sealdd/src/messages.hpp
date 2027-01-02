#pragma once

// The XML between a phone (its SEALDD client) and this server on SEALDD-UU, TS 24.543 V19.8.0 8.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "ue_tracking/xml_element.hpp"

namespace sealdd {

using ue_tracking::Element;

inline constexpr const char* kInfoType = "application/vnd.3gpp.seal-data-delivery-info+xml";

// The one message of the document, also when it is in <anyExt>. Nothing: it is none of this link.
std::optional<Element> read_message(const std::string& document);
// `in_extension`: connection-status-* are in <anyExt> (8.3).
std::string write_message(Element message, bool in_extension = false);

// <establishment-req> of a phone, 7.2.2.1.
struct Establishment {
    std::uint16_t flow = 0;
    std::string endpoint; // <endpoint-id>, the application server
    std::string service;  // may be empty
    bool tcp = false;
    std::int64_t lifetime_ms = 0; // 0: no end
};
std::optional<Establishment> parse_establishment(const Element& message);

struct Endpoint {
    std::string host;
    std::uint16_t port = 0;
};
// "192.0.2.1:5000", "[2001:db8::1]:5000" or "name:5000". Nothing: none of them.
std::optional<Endpoint> parse_endpoint(const std::string& text);

Element result(const std::string& name, const std::string& cause = {}); // no cause: success
Element descriptor(const std::string& address, std::uint16_t port, bool tcp);

// One of <measurements-notification>: what the phone has measured.
struct Measured {
    std::string what; // latency (ms), jitter (ns), packetloss (%), bitrate (Mbit/s)
    std::optional<std::int64_t> average, least, most, deviation;
};
std::vector<Measured> parse_measured(const Element& message);

} // namespace sealdd
