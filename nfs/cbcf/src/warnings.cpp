#include "warnings.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <regex>

#include "page_coding.hpp"

namespace cbcf {

using nlohmann::json;
namespace warning = ngap::warning;

namespace {

// A phone takes a message with an identifier and a serial number that it has had in the last 24
// hours for the same one (TS 23.041 8.2), so a message code rests that long.
constexpr auto kRest = std::chrono::hours(24);
constexpr std::uint16_t kCodes = 1024;

std::uint16_t code_of(std::uint16_t serial) {
    return (serial >> 4U) & 0x3ffU;
}
std::uint16_t next_update(std::uint16_t serial) {
    return static_cast<std::uint16_t>((serial & 0xfff0U) | ((serial + 1U) & 0xfU));
}

tl::unexpected<Refused> wrong(const std::string& attribute, const std::string& detail) {
    return tl::make_unexpected(Refused{400, attribute + ": " + detail, attribute});
}

std::optional<std::uint64_t> hex(const json& value, std::size_t digits) {
    static const std::regex kHex("[0-9A-Fa-f]+");
    if (!value.is_string()) {
        return std::nullopt;
    }
    const auto text = value.get<std::string>();
    return text.size() == digits && std::regex_match(text, kHex)
               ? std::optional(std::stoull(text, nullptr, 16))
               : std::nullopt;
}
std::optional<warning::Plmn> plmn(const json& value) {
    static const std::regex kMcc("\\d{3}");
    static const std::regex kMnc("\\d{2,3}");
    if (!value.is_object() || !value.value("mcc", json()).is_string() ||
        !value.value("mnc", json()).is_string()) {
        return std::nullopt;
    }
    warning::Plmn out{value.at("mcc"), value.at("mnc")};
    return std::regex_match(out.mcc, kMcc) && std::regex_match(out.mnc, kMnc) ? std::optional(out)
                                                                              : std::nullopt;
}

template <typename T, typename Read>
tl::expected<warning::Area, Refused> list_of(const json& value, const char* name, Read read) {
    std::vector<T> out;
    for (const auto& item : value) {
        const std::optional<T> one = read(item);
        if (!one.has_value()) {
            return wrong("area", std::string(name) + " cannot be read");
        }
        out.push_back(*one);
    }
    return out;
}

tl::expected<warning::Area, Refused> area_of(const json& request) {
    if (!request.contains("area")) {
        return warning::Area{};
    }
    const auto& area = request.at("area");
    if (!area.is_object() || area.size() != 1 || !area.begin()->is_array() ||
        area.begin()->empty() || area.begin()->size() > 65535) {
        return wrong("area", "one list of trackingAreas, cells or emergencyAreas is needed");
    }
    const auto& list = *area.begin();
    if (area.contains("trackingAreas")) {
        return list_of<warning::Tai>(
            list, "trackingAreas", [](const json& v) -> std::optional<warning::Tai> {
                const auto of = plmn(v.is_object() ? v.value("plmnId", json()) : json());
                const auto tac = hex(v.is_object() ? v.value("tac", json()) : json(), 6);
                return of.has_value() && tac.has_value()
                           ? std::optional(warning::Tai{*of, static_cast<std::uint32_t>(*tac)})
                           : std::nullopt;
            });
    }
    if (area.contains("cells")) {
        return list_of<warning::Cell>(
            list, "cells", [](const json& v) -> std::optional<warning::Cell> {
                const auto of = plmn(v.is_object() ? v.value("plmnId", json()) : json());
                const auto id = hex(v.is_object() ? v.value("nrCellId", json()) : json(), 9);
                return of.has_value() && id.has_value() ? std::optional(warning::Cell{*of, *id})
                                                        : std::nullopt;
            });
    }
    if (area.contains("emergencyAreas")) {
        return list_of<warning::EmergencyArea>(
            list, "emergencyAreas", [](const json& v) -> std::optional<warning::EmergencyArea> {
                const auto id = hex(v, 6);
                return id.has_value()
                           ? std::optional(warning::EmergencyArea{static_cast<std::uint32_t>(*id)})
                           : std::nullopt;
            });
    }
    return wrong("area", "only trackingAreas, cells or emergencyAreas");
}

// TS 23.041 9.3.24
tl::expected<std::uint16_t, Refused> etws_of(const json& etws) {
    constexpr std::array<const char*, 5> kTypes{
        "EARTHQUAKE", "TSUNAMI", "EARTHQUAKE_AND_TSUNAMI", "TEST", "OTHER"};
    if (!etws.is_object() || !etws.value("type", json()).is_string() ||
        !etws.value("emergencyUserAlert", json(false)).is_boolean() ||
        !etws.value("popup", json(false)).is_boolean()) {
        return wrong("etws", "type, emergencyUserAlert or popup cannot be read");
    }
    const auto type = etws.at("type").get<std::string>();
    const auto* const it = std::ranges::find(kTypes, type);
    if (it == kTypes.end()) {
        return wrong("etws", "no such type");
    }
    return static_cast<std::uint16_t>(((it - kTypes.begin()) << 9U) |
                                      (etws.value("emergencyUserAlert", false) ? 0x100U : 0U) |
                                      (etws.value("popup", false) ? 0x80U : 0U));
}

std::optional<std::int64_t>
number(const json& request, const char* name, std::int64_t least, std::int64_t most) {
    const auto it = request.find(name);
    if (it == request.end() || !it->is_number_integer()) {
        return std::nullopt;
    }
    const auto value = it->get<std::int64_t>();
    return value >= least && value <= most ? std::optional(value) : std::nullopt;
}

json cell_json(const warning::Cell& cell) {
    return {{"plmnId", {{"mcc", cell.plmn.mcc}, {"mnc", cell.plmn.mnc}}},
            {"nrCellId", fmt::format("{:09x}", cell.id)}};
}

std::int64_t seconds(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count();
}
Clock::time_point time_of(const json& value) {
    return Clock::time_point(std::chrono::seconds(value.get<std::int64_t>()));
}

// When the last broadcast is over, or earlier when the request says so.
std::optional<Clock::time_point>
end_of(const json& request, const warning::WriteReplace& message, Clock::time_point started) {
    std::optional<Clock::time_point> out;
    if (message.broadcasts != 0) {
        out = started +
              std::chrono::seconds(std::int64_t{message.repetition_seconds} * message.broadcasts);
    }
    if (request.contains("endsAt")) {
        const auto at = sbi_core::parse_rfc3339(request.at("endsAt").get<std::string>());
        out = out.has_value() ? std::min(*out, *at) : at;
    }
    return out;
}

} // namespace

std::optional<std::uint16_t> scope_of(const json& request) {
    const auto scope = request.value("scope", json("PLMN"));
    constexpr std::array<const char*, 4> kScopes{"CELL_IMMEDIATE", "PLMN", "TRACKING_AREA", "CELL"};
    const auto* const it = std::ranges::find_if(kScopes, [&](const char* s) { return scope == s; });
    return it == kScopes.end() ? std::nullopt
                               : std::optional(static_cast<std::uint16_t>(it - kScopes.begin()));
}

tl::expected<warning::WriteReplace, Refused> message_of(const json& request) {
    if (!request.is_object()) {
        return wrong("body", "not an object");
    }
    static const std::set<std::string> kKnown{"messageIdentifier",
                                              "scope",
                                              "text",
                                              "language",
                                              "etws",
                                              "area",
                                              "repetitionSeconds",
                                              "broadcasts",
                                              "endsAt"};
    for (const auto& [name, value] : request.items()) {
        if (!kKnown.contains(name)) { // a wrong word here must not send a warning to all cells
            return wrong(name, "no such attribute");
        }
    }
    warning::WriteReplace out;
    out.concurrent = true; // or it would end the other warnings of the cell, TS 38.413 8.9.1.2
    // TS 23.041 9.4.1.2.2: those of the Public Warning System.
    const auto identifier = number(request, "messageIdentifier", 4352, 6399);
    if (!identifier.has_value()) {
        return wrong("messageIdentifier", "a number from 4352 to 6399 is needed");
    }
    out.message_id = static_cast<std::uint16_t>(*identifier);
    if (!scope_of(request).has_value()) {
        return wrong("scope", "CELL_IMMEDIATE, PLMN, TRACKING_AREA or CELL");
    }
    if (!request.contains("text") && !request.contains("etws")) {
        return wrong("text", "text or etws is needed");
    }
    if (request.contains("text")) {
        const auto language = request.value("language", json(""));
        if (!request.at("text").is_string() || !language.is_string()) {
            return wrong("text", "text and language are strings");
        }
        const auto pages =
            pages_of(request.at("text").get<std::string>(), language.get<std::string>());
        if (!pages.has_value()) {
            return wrong("text", pages.error());
        }
        out.coding = pages->coding;
        out.contents = pages->contents;
    }
    if (request.contains("etws")) {
        const auto type = etws_of(request.at("etws"));
        if (!type.has_value()) {
            return tl::make_unexpected(type.error());
        }
        out.etws_type = *type;
    }
    const auto repetition = number(request, "repetitionSeconds", 1, 131071);
    if (!repetition.has_value()) {
        return wrong("repetitionSeconds", "a number from 1 to 131071 is needed");
    }
    out.repetition_seconds = static_cast<std::uint32_t>(*repetition);
    if (request.contains("broadcasts")) {
        const auto broadcasts = number(request, "broadcasts", 0, 65535);
        if (!broadcasts.has_value()) {
            return wrong("broadcasts", "a number from 0 to 65535; 0 is until it is cancelled");
        }
        out.broadcasts = static_cast<std::uint16_t>(*broadcasts);
    }
    if (request.contains("endsAt") &&
        (!request.at("endsAt").is_string() ||
         !sbi_core::parse_rfc3339(request.at("endsAt").get<std::string>()).has_value())) {
        return wrong("endsAt", "not a date-time of RFC 3339");
    }
    auto area = area_of(request);
    if (!area.has_value()) {
        return tl::make_unexpected(area.error());
    }
    out.area = std::move(*area);
    return out;
}

Warnings::Warnings(nf_config::StateMap& state, std::size_t most) : state_(state), most_(most) {
    for (const auto& [id, value] : state_.load()) {
        const auto stored = json::parse(value);
        Warning w;
        w.request = stored.at("request");
        w.by = stored.at("by");
        w.message = message_of(w.request).value();
        w.message.serial = stored.at("serial");
        w.state = static_cast<State>(stored.at("state").get<int>());
        w.started = time_of(stored.at("started"));
        w.ends = end_of(w.request, w.message, w.started);
        if (stored.contains("ended")) {
            w.ended = time_of(stored.at("ended"));
        }
        for (const auto& c : stored.at("cancels")) {
            w.cancels.push_back(
                {c.at("serial"), message_of(c.at("request")).value().area, c.at("request"), {}});
        }
        all_.emplace(id, std::move(w));
    }
}

void Warnings::keep(const std::string& id, const Warning& w) {
    json stored{{"request", w.request},
                {"by", w.by},
                {"serial", w.message.serial},
                {"state", static_cast<int>(w.state)},
                {"started", seconds(w.started)},
                {"cancels", json::array()}};
    if (w.ended.has_value()) {
        stored["ended"] = seconds(*w.ended);
    }
    for (const auto& c : w.cancels) {
        stored["cancels"].push_back(json{{"serial", c.serial}, {"request", c.request}});
    }
    state_.put(id, stored.dump());
}

void Warnings::end(const std::string& id, Warning& w, State state, Clock::time_point now) {
    w.state = state;
    w.ended = now;
    w.cancels.push_back({w.message.serial, w.message.area, w.request, {}});
    keep(id, w);
    spdlog::warn("cbcf: warning {:04x}/{:04x} {}",
                 w.message.message_id,
                 w.message.serial,
                 state == State::Ended ? "has ended" : "is cancelled");
}

void Warnings::tidy(Clock::time_point now) {
    for (auto it = all_.begin(); it != all_.end();) {
        auto& [id, w] = *it;
        if (w.state == State::Active && w.ends.has_value() && *w.ends <= now) {
            end(id, w, State::Ended, now);
        }
        if (w.ended.has_value() && *w.ended + kRest <= now) {
            state_.remove(id);
            it = all_.erase(it);
        } else {
            ++it;
        }
    }
}

json Warnings::shown(const std::string& id, const Warning& w) const {
    json out = w.request;
    out["id"] = id;
    out["createdBy"] = w.by;
    out["serialNumber"] = w.message.serial;
    out["state"] = w.state == State::Active  ? "ACTIVE"
                   : w.state == State::Ended ? "ENDED"
                                             : "CANCELLED";
    out["startedAt"] = sbi_core::format_rfc3339(w.started);
    if (w.ended.has_value()) {
        out["endedAt"] = sbi_core::format_rfc3339(*w.ended);
    }
    out["amfs"] = w.sent;
    out["broadcastingCells"] = json::array();
    for (const auto& [key, cell] : w.cells) {
        out["broadcastingCells"].push_back(cell);
    }
    out["nodesWithoutCells"] = json::array();
    for (const auto& [key, node] : w.silent) {
        out["nodesWithoutCells"].push_back(node);
    }
    return out;
}

tl::expected<json, Refused>
Warnings::create(const json& request, const std::string& by, Clock::time_point now) {
    auto message = message_of(request);
    if (!message.has_value()) {
        return tl::make_unexpected(message.error());
    }
    const std::lock_guard lock(mutex_);
    tidy(now);
    std::set<std::uint16_t> used;
    for (const auto& [id, w] : all_) {
        if (w.message.message_id == message->message_id) {
            used.insert(code_of(w.message.serial));
        }
    }
    std::uint16_t code = 0;
    while (used.contains(code)) {
        ++code;
    }
    if (all_.size() >= most_ || code >= kCodes) {
        return tl::make_unexpected(Refused{503, "too many warnings of the last 24 hours", ""});
    }
    message->serial = static_cast<std::uint16_t>((*scope_of(request) << 14U) | (code << 4U));
    Warning w;
    w.request = request;
    w.by = by;
    w.message = std::move(*message);
    w.started = now;
    w.ends = end_of(request, w.message, now);
    if (w.ends.has_value() && *w.ends <= now) {
        return wrong("endsAt", "is over");
    }
    const auto id = sbi_core::generate_uuid_v4();
    keep(id, w);
    const auto& kept = all_.emplace(id, std::move(w)).first->second;
    return shown(id, kept);
}

tl::expected<json, Refused> Warnings::replace(const std::string& id,
                                              const json& request,
                                              const std::string& by,
                                              Clock::time_point now) {
    auto message = message_of(request);
    const std::lock_guard lock(mutex_);
    tidy(now);
    const auto it = all_.find(id);
    if (it == all_.end()) {
        return tl::make_unexpected(Refused{404, "no such warning", ""});
    }
    if (!message.has_value()) {
        return tl::make_unexpected(message.error());
    }
    auto w = it->second;
    if (w.state != State::Active) {
        return tl::make_unexpected(Refused{409, "this warning has ended", ""});
    }
    if (message->message_id != w.message.message_id || scope_of(request) != scope_of(w.request)) {
        return wrong("messageIdentifier", "it and the scope stay the same for an update");
    }
    const auto ends = end_of(request, *message, now);
    if (ends.has_value() && *ends <= now) {
        return wrong("endsAt", "is over");
    }
    message->serial = next_update(w.message.serial);
    w.cancels.push_back({w.message.serial, w.message.area, w.request, {}});
    // After 16 updates its number comes again: that one is no longer to be cancelled.
    std::erase_if(w.cancels, [&](const Cancel& c) { return c.serial == message->serial; });
    w.request = request;
    w.by = by;
    w.message = std::move(*message);
    w.started = now;
    w.ends = ends;
    w.sent.clear();
    w.cells.clear();
    w.silent.clear();
    keep(id, w);
    it->second = std::move(w);
    return shown(id, it->second);
}

bool Warnings::cancel(const std::string& id, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    tidy(now);
    const auto it = all_.find(id);
    if (it == all_.end()) {
        return false;
    }
    if (it->second.state == State::Active) {
        end(id, it->second, State::Cancelled, now);
    }
    return true;
}

std::optional<json> Warnings::get(const std::string& id, Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    tidy(now);
    const auto it = all_.find(id);
    return it == all_.end() ? std::nullopt : std::make_optional<json>(shown(id, it->second));
}

json Warnings::all(Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    tidy(now);
    auto out = json::array();
    for (const auto& [id, w] : all_) {
        out.push_back(shown(id, w));
    }
    return out;
}

std::vector<Order> Warnings::on_air(Clock::time_point now) {
    const std::lock_guard lock(mutex_);
    tidy(now);
    std::vector<Order> out;
    for (const auto& [id, w] : all_) {
        if (w.state != State::Active) {
            continue;
        }
        auto message = w.message;
        if (message.broadcasts != 0) { // only those that are left
            const auto done = (seconds(now) - seconds(w.started)) / message.repetition_seconds;
            message.broadcasts = static_cast<std::uint16_t>(
                std::max<std::int64_t>(1, std::int64_t{message.broadcasts} - done));
        }
        out.push_back({id, false, std::move(message)});
    }
    return out;
}

std::vector<Order> Warnings::orders(const std::string& amf, Clock::time_point now) {
    auto out = on_air(now);
    const std::lock_guard lock(mutex_);
    std::erase_if(out, [&](const Order& order) {
        const auto it = all_.find(order.warning);
        return it == all_.end() || it->second.sent.contains(amf);
    });
    // The new content first: the area is never without a warning.
    for (const auto& [id, w] : all_) {
        for (const auto& c : w.cancels) {
            if (!c.done.contains(amf)) {
                Order order{id, true, {}};
                order.message.message_id = w.message.message_id;
                order.message.serial = c.serial;
                order.message.area = c.area;
                out.push_back(std::move(order));
            }
        }
    }
    return out;
}

void Warnings::delivered(const std::string& amf, const Order& order) {
    const std::lock_guard lock(mutex_);
    const auto it = all_.find(order.warning);
    if (it == all_.end()) {
        return;
    }
    auto& w = it->second;
    if (!order.cancel) {
        if (w.message.serial == order.message.serial) {
            w.sent.insert(amf);
        }
        return;
    }
    for (auto& c : w.cancels) {
        if (c.serial == order.message.serial) {
            c.done.insert(amf);
        }
    }
}

std::optional<Clock::time_point> Warnings::next_end() {
    const std::lock_guard lock(mutex_);
    std::optional<Clock::time_point> out;
    for (const auto& [id, w] : all_) {
        if (w.state == State::Active && w.ends.has_value() &&
            (!out.has_value() || *w.ends < *out)) {
            out = w.ends;
        }
    }
    return out;
}

void Warnings::answered(const warning::Message& message, const json& node) {
    const std::lock_guard lock(mutex_);
    for (auto& [id, w] : all_) {
        if (w.message.message_id != message.message_id || w.message.serial != message.serial) {
            continue;
        }
        const bool written = message.procedure == warning::kWriteReplace;
        for (const auto& cell : message.cells) {
            const auto value = cell_json(cell);
            if (written && w.state == State::Active) {
                w.cells[value.dump()] = value;
            } else if (!written) {
                w.cells.erase(value.dump());
            }
        }
        if (written && !node.is_null()) {
            w.silent[node.dump()] = node;
        }
    }
}

void Warnings::lost(const std::vector<warning::Cell>& cells) {
    const std::lock_guard lock(mutex_);
    for (auto& [id, w] : all_) {
        for (const auto& cell : cells) {
            w.cells.erase(cell_json(cell).dump());
        }
    }
}

} // namespace cbcf
