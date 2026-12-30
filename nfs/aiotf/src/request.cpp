#include "request.hpp"

#include <algorithm>
#include <limits>
#include <utility>

#include "aka_crypto/eap_aka_prime.hpp"

namespace aiotf {

using ngap::aiot::Area;
using nlohmann::json;

namespace {

std::optional<std::uint32_t> hexadecimal(const json& value, std::size_t digits) {
    if (!value.is_string()) {
        return std::nullopt;
    }
    const auto& text = value.get_ref<const std::string&>();
    if (text.size() != digits || text.find_first_not_of("0123456789abcdefABCDEF") != text.npos) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(std::stoul(text, nullptr, 16));
}
std::optional<ngap::aiot::Plmn> plmn_of(const json& value) {
    if (!value.is_object() || !value.contains("mcc") || !value.contains("mnc") ||
        !value.at("mcc").is_string() || !value.at("mnc").is_string()) {
        return std::nullopt;
    }
    ngap::aiot::Plmn out{value.at("mcc").get<std::string>(), value.at("mnc").get<std::string>()};
    const auto digits = [](const std::string& text) {
        return text.find_first_not_of("0123456789") == std::string::npos;
    };
    if (out.mcc.size() != 3 || (out.mnc.size() != 2 && out.mnc.size() != 3) || !digits(out.mcc) ||
        !digits(out.mnc)) {
        return std::nullopt;
    }
    return out;
}
std::optional<std::vector<Area>> areas_of(const json& list) {
    std::vector<Area> out;
    if (!list.is_array()) {
        return std::nullopt;
    }
    for (const auto& id : list) {
        const auto area = area_of(id);
        if (!area.has_value()) {
            return std::nullopt;
        }
        out.push_back(*area);
    }
    return out;
}
std::optional<aiot::Bytes> octets(const json& value) {
    return value.is_string() ? aka_crypto::eap::base64_decode(value.get<std::string>())
                             : std::nullopt;
}
bool has(const std::vector<Area>& areas, const Area& area) {
    return std::ranges::find(areas, area) != areas.end();
}
bool overlap(const std::vector<Area>& a, const std::vector<Area>& b) {
    return std::ranges::any_of(a, [&](const Area& area) { return has(b, area); });
}

std::unexpected<Refusal> wrong(std::string attribute, std::string detail) {
    return std::unexpected(
        Refusal{400, "MANDATORY_IE_INCORRECT", std::move(detail), std::move(attribute)});
}
Refusal forbidden(std::string cause, std::string detail) {
    return {403, std::move(cause), std::move(detail)};
}

bool is_allowed(const std::vector<Request::Allowed>& allowed, const aiot::Bytes& device) {
    return std::ranges::any_of(allowed, [&](const Request::Allowed& entry) {
        return entry.filter.empty() ? entry.device == device : aiot::matches(entry.filter, device);
    });
}

} // namespace

std::optional<Area> area_of(const json& id) {
    if (!id.is_object() || id.contains("nid") || !id.contains("plmnId") ||
        !id.contains("aiotAreaCode")) {
        return std::nullopt;
    }
    const auto plmn = plmn_of(id.at("plmnId"));
    const auto code = hexadecimal(id.at("aiotAreaCode"), 6);
    if (!plmn.has_value() || !code.has_value()) {
        return std::nullopt;
    }
    return Area{*plmn, *code};
}
json area_id(const Area& area) {
    constexpr const char* kDigits = "0123456789abcdef";
    std::string code;
    for (int shift = 20; shift >= 0; shift -= 4) {
        code += kDigits[area.code >> shift & 0xF];
    }
    return {{"plmnId", {{"mcc", area.plmn.mcc}, {"mnc", area.plmn.mnc}}}, {"aiotAreaCode", code}};
}

std::expected<std::vector<Node>, std::string> read_nodes(const json& configured) {
    std::vector<Node> out;
    if (!configured.is_array()) {
        return std::unexpected("not a list");
    }
    for (const auto& entry : configured) {
        const auto name = "[" + std::to_string(out.size()) + "]";
        Node node;
        node.id = entry.value("ran_node_id", json());
        const auto plmn = plmn_of(node.id.is_object() ? node.id.value("plmnId", json()) : json());
        const auto gnb = node.id.is_object() ? node.id.value("gNbId", json()) : json();
        const auto bits = gnb.is_object() ? gnb.value("bitLength", 0) : 0;
        const auto value = gnb.is_object() ? hexadecimal(gnb.value("gNBValue", json()),
                                                         static_cast<std::size_t>((bits + 3) / 4))
                                           : std::nullopt;
        if (!plmn.has_value() || !value.has_value() || bits < 22 || bits > 32) {
            return std::unexpected(name + ".ran_node_id: not the GlobalRanNodeId of a gNB");
        }
        node.gnb = {*plmn, *value, bits};
        node.amf_base_url = entry.value("amf_base_url", "");
        if (node.amf_base_url.empty()) {
            return std::unexpected(name + ".amf_base_url is missing");
        }
        const auto areas = areas_of(entry.value("areas", json::array()));
        if (!areas.has_value()) {
            return std::unexpected(name + ".areas: not AiotAreaId without a NID");
        }
        node.areas = *areas;
        for (const auto& item : entry.value("readers", json::array())) {
            const auto of_reader = areas_of(item.value("areas", json::array()));
            const auto index = item.value("index", 0);
            if (!of_reader.has_value() || index < 1 || index > 65535 ||
                std::ranges::any_of(node.readers,
                                    [&](const Reader& r) { return r.index == index; })) {
                return std::unexpected(name + ".readers: an area or an index that is wrong");
            }
            node.readers.push_back(
                {static_cast<std::uint16_t>(index), *of_reader, item.value("location", json())});
        }
        if (std::ranges::any_of(out, [&](const Node& n) { return n.gnb == node.gnb; })) {
            return std::unexpected(name + ".ran_node_id is there twice");
        }
        out.push_back(std::move(node));
    }
    return out;
}

bool Request::concerns(const aiot::Bytes& device) const {
    if (!devices.empty() && std::ranges::find(devices, device) == devices.end()) {
        return false;
    }
    if (filter.has_value()) {
        const auto elements = aiot::parse_filter(*filter);
        if (!elements.has_value() || !aiot::matches(*elements, device)) {
            return false;
        }
    }
    return !allowed.has_value() || is_allowed(*allowed, device);
}

std::expected<Request, Refusal> read_request(const json& body, bool command, const Limits& limits) {
    Request out;
    out.af = body.at("afId").get<std::string>();
    out.notify = body.at("notifUri").get<std::string>();
    if (!body.contains("targetArea") && !body.contains("targetDevices")) {
        return std::unexpected(Refusal{
            400, "MANDATORY_IE_MISSING", "targetArea or targetDevices is needed", "targetArea"});
    }
    if (body.contains("targetArea")) {
        // An area that cannot be read is one that nobody here serves.
        out.areas.emplace();
        for (const auto& id : body.at("targetArea").at("areaIds")) {
            if (const auto area = area_of(id); area.has_value()) {
                out.areas->push_back(*area);
            }
        }
    }
    if (body.contains("targetDevices")) {
        const auto& target = body.at("targetDevices");
        if (target.contains("devices") == target.contains("filteringInfo")) {
            return wrong("targetDevices", "either devices or filteringInfo");
        }
        if (target.contains("filteringInfo")) {
            out.filter = octets(target.at("filteringInfo"));
            const auto elements = aiot::parse_filter(out.filter.value_or(aiot::Bytes{}));
            if (!elements.has_value()) {
                return std::unexpected(forbidden("AIOT_TARGETS_ERROR", elements.error()));
            }
        } else {
            for (const auto& id : target.at("devices")) {
                auto device = octets(id);
                if (!device.has_value() || !aiot::parse_device_id(*device).has_value()) {
                    return std::unexpected(
                        forbidden("AIOT_TARGETS_ERROR", "not an AIoT Device Permanent Identifier"));
                }
                if (std::ranges::find(out.devices, *device) == out.devices.end()) {
                    out.devices.push_back(std::move(*device));
                }
            }
            if (out.devices.empty()) {
                return wrong("targetDevices", "no device");
            }
            if (out.devices.size() > limits.most_named_devices) {
                return std::unexpected(
                    forbidden("AIOT_TARGETS_ERROR", "too many named devices (max_named_devices)"));
            }
        }
    }
    if (body.contains("numDevices")) {
        const auto about = body.at("numDevices").get<std::uint64_t>();
        if (about > 0) {
            out.about = static_cast<std::uint16_t>(std::min<std::uint64_t>(about, 65535));
        }
    }
    if (body.contains("timeInterval")) {
        out.interval = std::chrono::seconds(body.at("timeInterval").get<std::int64_t>());
        if (*out.interval < limits.least_interval) {
            // Spelled as in TS 29.569 table 6.1.7.3-1.
            return std::unexpected(forbidden("INVALID_AGGR_TIME_INVERTAVAL",
                                             "shorter than min_time_interval_seconds"));
        }
    }
    out.locations = body.value("devLocReqInd", false);
    if (!command) {
        return out;
    }

    const auto type = body.at("commandType").get<std::string>();
    if (type == "PERMANENT_DISABLE") {
        out.command = Command::Disable;
        return out;
    }
    if (type != "READ" && type != "WRITE") {
        return wrong("commandType", "an unknown command");
    }
    out.command = type == "READ" ? Command::Read : Command::Write;
    for (const auto* attribute : {"offset", "length"}) {
        if (!body.contains(attribute)) {
            return std::unexpected(
                Refusal{400, "MANDATORY_IE_MISSING", "a " + type + " needs it", attribute});
        }
    }
    const auto offset = body.at("offset").get<std::uint64_t>();
    const auto length = body.at("length").get<std::uint64_t>();
    if (offset > std::numeric_limits<std::uint16_t>::max()) {
        return wrong("offset", "more than 65535");
    }
    if (length > aiot::nas::kMostData) {
        return std::unexpected(
            forbidden("APP_DATA_TOO_LONG", "more than 84 octets (TS 24.369 7.2.4)"));
    }
    if (length == 0) {
        return wrong("length", "nothing");
    }
    out.offset = static_cast<std::uint16_t>(offset);
    out.length = static_cast<std::uint8_t>(length);
    if (out.command == Command::Write) {
        const auto data = octets(body.value("data", json()));
        if (!data.has_value() || data->size() != length) {
            return wrong("data", "not as many octets as length says, in Base64");
        }
        out.data = *data;
    }
    return out;
}

std::optional<Refusal> authorize(Request& request, const json& authorization) {
    const auto refuse = [](const char* why) { return forbidden("AF_NOT_AUTHORIZED", why); };
    if (authorization.contains("allowedServiceOperations")) {
        const char* operation = request.command == Command::None    ? "INVENTORY"
                                : request.command == Command::Read  ? "READ"
                                : request.command == Command::Write ? "WRITE"
                                                                    : "PERMANENT_DISABLE";
        const auto& operations = authorization.at("allowedServiceOperations");
        if (std::ranges::find(operations, json(operation)) == operations.end()) {
            return refuse("this AF may not request this operation");
        }
    }
    if (authorization.contains("allowedArea")) {
        const auto allowed = areas_of(authorization.at("allowedArea").at("areaIds"));
        if (!allowed.has_value()) {
            return refuse("the allowed area of this AF cannot be read");
        }
        if (!request.areas.has_value()) {
            request.areas = allowed;
        } else if (!std::ranges::all_of(*request.areas,
                                        [&](const Area& area) { return has(*allowed, area); })) {
            return refuse("this AF may not request it in this area");
        }
    }
    if (authorization.contains("allowedTargetAiotDevices")) {
        request.allowed.emplace();
        for (const auto& entry : authorization.at("allowedTargetAiotDevices")) {
            Request::Allowed allowed;
            if (entry.contains("aiotDevPermId")) {
                allowed.device = octets(entry.at("aiotDevPermId")).value_or(aiot::Bytes{});
            } else if (entry.contains("filteringInfo")) {
                const auto information = octets(entry.at("filteringInfo"));
                allowed.filter = aiot::parse_filter(information.value_or(aiot::Bytes{}))
                                     .value_or(std::vector<aiot::FilterElement>{});
            }
            if (!allowed.device.empty() || !allowed.filter.empty()) {
                request.allowed->push_back(std::move(allowed));
            }
        }
        if (!std::ranges::all_of(request.devices, [&](const aiot::Bytes& device) {
                return is_allowed(*request.allowed, device);
            })) {
            return forbidden("AIOT_TARGETS_ERROR", "this AF may not reach all of these devices");
        }
    }
    return std::nullopt;
}

std::vector<Chosen> choose(const std::vector<Node>& nodes, const Request& request) {
    std::vector<Chosen> out;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        Chosen chosen{.node = i, .readers = {}, .areas = {}};
        if (!request.areas.has_value()) {
            out.push_back(chosen); // all that it has
            continue;
        }
        for (const auto& reader : node.readers) {
            if (overlap(*request.areas, reader.areas)) {
                chosen.readers.push_back({node.gnb, reader.index});
            }
        }
        std::ranges::copy_if(node.areas, std::back_inserter(chosen.areas), [&](const Area& area) {
            return has(*request.areas, area);
        });
        if (!chosen.readers.empty() || !chosen.areas.empty()) {
            out.push_back(std::move(chosen));
        }
    }
    return out;
}

} // namespace aiotf
