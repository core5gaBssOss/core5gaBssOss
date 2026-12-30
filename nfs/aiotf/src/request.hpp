#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <ngap_core/aiot.hpp>
#include <optional>
#include <string>
#include <vector>

#include "aiot/identity.hpp"
#include "aiot/nas.hpp"

// What an application asks for, whether it may, and which NG-RAN nodes do it: TS 23.369 V19.5.0
// 5.3.3 and 5.6, TS 29.569 V19.3.0 5.2.2 (ADR-0981).

namespace aiotf {

// TS 23.369 5.3.3: the NG-RAN configuration information.
struct Reader {
    std::uint16_t index = 1;
    std::vector<ngap::aiot::Area> areas;
    nlohmann::json location; // AIoTDeviceLoc of TS29569_Naiotf_AIoT.yaml, or null
};
struct Node {
    nlohmann::json id; // GlobalRanNodeId of TS29571_CommonData.yaml
    ngap::aiot::GnbId gnb;
    std::string amf_base_url;
    std::vector<ngap::aiot::Area> areas; // those that are not of a reader below
    std::vector<Reader> readers;
};
std::expected<std::vector<Node>, std::string> read_nodes(const nlohmann::json& configured);

// Of an AiotAreaId; nothing for one with a NID, which no node here serves.
std::optional<ngap::aiot::Area> area_of(const nlohmann::json& id);
nlohmann::json area_id(const ngap::aiot::Area& area);

struct Limits {
    std::chrono::seconds least_interval{1};
    std::size_t most_named_devices = 100;
};

enum class Command : std::uint8_t { None, Read, Write, Disable };

struct Request {
    std::string af;
    std::string notify;
    std::optional<std::vector<ngap::aiot::Area>> areas; // else anywhere
    // Named devices, or a filter, or all.
    std::vector<aiot::Bytes> devices;
    std::optional<aiot::Bytes> filter;
    std::optional<std::uint16_t> about;           // how many devices
    std::optional<std::chrono::seconds> interval; // between reports
    bool locations = false;
    Command command = Command::None;
    std::uint16_t offset = 0;
    std::uint8_t length = 1; // to read
    aiot::Bytes data;        // to write

    // What the AF may reach, when that is less than all: any of these.
    struct Allowed {
        aiot::Bytes device; // or
        std::vector<aiot::FilterElement> filter;
    };
    std::optional<std::vector<Allowed>> allowed;

    // Whether this device was asked for and may be shown to the AF.
    bool concerns(const aiot::Bytes& device) const;
};
struct Refusal {
    int status = 400;
    std::string cause;
    std::string detail;
    std::string attribute{}; // that is wrong
};

// `body` is an InventoryReq, or a CommandReq when `command` is true.
std::expected<Request, Refusal>
read_request(const nlohmann::json& body, bool command, const Limits& limits);

// TS 23.369 5.6 with an IndividualAfAuthorizationData; what that does not say is not limited.
// Narrows `request` to what the AF may do.
std::optional<Refusal> authorize(Request& request, const nlohmann::json& authorization);

// The nodes to ask, and what of each. Empty: nobody serves these areas.
struct Chosen {
    std::size_t node = 0;
    std::vector<ngap::aiot::Reader> readers;
    std::vector<ngap::aiot::Area> areas;
};
std::vector<Chosen> choose(const std::vector<Node>& nodes, const Request& request);

} // namespace aiotf
