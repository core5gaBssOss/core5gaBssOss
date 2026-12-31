#include "clients.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <map>
#include <string_view>
#include <utility>

#include "discovery.hpp"

namespace ees {

using nlohmann::json;

namespace {

// A number with nothing behind it.
std::optional<double> number_of(std::string_view text) {
    double out = 0.0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
    return error == std::errc{} && end == text.data() + text.size() ? std::optional(out)
                                                                    : std::nullopt;
}

// BitRate of TS 29.571 in bit/s.
std::optional<double> bit_rate(const std::string& text) {
    static const std::map<std::string, double, std::less<>> kUnits{
        {"bps", 1.0}, {"Kbps", 1e3}, {"Mbps", 1e6}, {"Gbps", 1e9}, {"Tbps", 1e12}};
    const auto space = text.find(' ');
    if (space == std::string::npos) {
        return std::nullopt;
    }
    const auto unit = kUnits.find(text.substr(space + 1));
    const auto value = number_of(std::string_view(text).substr(0, space));
    return unit == kUnits.end() || !value.has_value() ? std::nullopt
                                                      : std::optional(*value * unit->second);
}

// The value of a KPI in one unit for both sides.
std::optional<double> amount(const json& kpis, const char* name) {
    const auto it = kpis.find(name);
    if (it == kpis.end()) {
        return std::nullopt;
    }
    if (it->is_number()) {
        return it->get<double>();
    }
    const auto text = it->get<std::string>();
    return std::string_view(name) == "connBand" ? bit_rate(text) : number_of(text);
}

// "Suffice all information included in the minimumReqSvcKPIs". What the server does not say, or
// what is no number (the client's resources are text), is not known to suffice.
bool suffices(const json& server, const json& wanted) {
    struct Kpi {
        const char* client; // ACServiceKPIs
        const char* server; // EASServiceKPI
    };
    constexpr std::array<Kpi, 7> kAtLeast{{{"connBand", "connBand"},
                                           {"reqRate", "maxReqRate"},
                                           {"avail", "avail"},
                                           {"reqComp", "avlComp"},
                                           {"reqGrapComp", "avlGraComp"},
                                           {"reqMem", "avlMem"},
                                           {"reqStrg", "avlStrg"}}};
    const auto enough = std::ranges::all_of(kAtLeast, [&](const Kpi& kpi) {
        if (!wanted.contains(kpi.client)) {
            return true;
        }
        const auto need = amount(wanted, kpi.client);
        const auto have = amount(server, kpi.server);
        return need.has_value() && have.has_value() && *have >= *need;
    });
    if (!enough || !wanted.contains("respTime")) {
        return enough;
    }
    const auto need = amount(wanted, "respTime");    // seconds
    const auto have = amount(server, "maxRespTime"); // milliseconds
    return need.has_value() && have.has_value() && *have <= *need * 1000.0;
}

const json& scenarios_in(const json& object, const char* name) {
    static const json kNone = json::array();
    const auto it = object.find(name);
    return it == object.end() ? kNone : *it;
}

} // namespace

std::optional<std::string> client_error(const json& registration) {
    if (registration.value("eecId", "").empty()) {
        return "eecId is empty";
    }
    // "If EEC context ID is included [...], it shall also include Source EES ID and Source EES
    // Endpoint".
    if (registration.contains("eecCntxId") &&
        (!registration.contains("srcEesId") || !registration.contains("endPt"))) {
        return "eecCntxId needs srcEesId and endPt";
    }
    for (const auto& client : registration.value("acProfs", json::array())) {
        if (client.value("acId", "").empty()) {
            return "acProfs: acId is empty";
        }
    }
    return std::nullopt;
}

Served serve(const json& registration, const std::vector<Registrations::Registration>& servers) {
    Served out;
    const auto clients = registration.value("acProfs", json::array());
    out.any = clients.empty();
    for (const auto& client : clients) {
        bool there = false; // a server for this client, whatever it is able to do
        const Registrations::Registration* chosen = nullptr;
        for (const auto& server : servers) {
            // The filters of a discovery: the client, its servers, and that it is open.
            json request{
                {"easDiscoveryFilter", {{"acChars", json::array({{{"acProf", client}}})}}}};
            if (!fits(server.profile, request)) {
                continue;
            }
            there = true;
            // The client, the EEC and the server "have to support" one of the client's ways of
            // moving; the server's are looked at by fits().
            if (const auto& wanted = scenarios_in(client, "acSvcContSupp"); !wanted.empty()) {
                json shared = json::array();
                for (const auto& way : scenarios_in(registration, "eecSvcContSupp")) {
                    if (std::ranges::find(wanted, way) != wanted.end()) {
                        shared.push_back(way);
                    }
                }
                if (shared.empty()) {
                    continue;
                }
                request["eecSvcContinuity"] = std::move(shared);
                if (!fits(server.profile, request)) {
                    continue;
                }
            }
            const auto needed = client.value("eass", json::array());
            const auto able =
                needed.empty() || std::ranges::any_of(needed, [&](const json& detail) {
                    return detail.at("easId") == server.profile.at("easId") &&
                           suffices(server.profile.value("svcKpi", json::object()),
                                    detail.value("minimumReqSvcKPIs", json::object()));
                });
            if (able) {
                chosen = &server;
                break;
            }
        }
        if (chosen == nullptr) {
            out.unfulfilled.push_back(
                {{"acId", client.at("acId")},
                 {"reason", there ? "REQ_UNFULFILLED" : "EAS_NOT_AVAILABLE"}});
            continue;
        }
        out.any = true;
        json found{{"eas", chosen->profile}};
        if (chosen->expires.has_value()) {
            found["lifeTime"] = sbi_core::format_rfc3339(*chosen->expires);
        }
        if (std::ranges::find(out.chosen, found) == out.chosen.end()) {
            out.chosen.push_back(std::move(found));
        }
    }
    return out;
}

json to_json(const Client& client) {
    json out{{"owner", client.owner},
             {"contextId", client.context_id},
             {"content", client.content},
             {"used", client.used}};
    if (client.expires.has_value()) {
        out["expires"] = std::chrono::duration_cast<std::chrono::milliseconds>(
                             client.expires->time_since_epoch())
                             .count();
    }
    return out;
}

Client client_of(const json& stored) {
    Client out{.owner = stored.at("owner").get<std::string>(),
               .context_id = stored.at("contextId").get<std::string>(),
               .expires = std::nullopt,
               .content = stored.at("content"),
               .used = stored.value("used", json::object())};
    if (stored.contains("expires")) {
        out.expires = Registrations::Clock::time_point(
            std::chrono::milliseconds(stored.at("expires").get<std::int64_t>()));
    }
    return out;
}

} // namespace ees
