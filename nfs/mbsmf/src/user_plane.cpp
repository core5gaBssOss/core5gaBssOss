#include "user_plane.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <random>
#include <set>
#include <utility>
#include <vector>

#include "mbs_policy/decision.hpp"
#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/mbs_ies.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"
#include "qos_flows.hpp"

namespace mbsmf {

using nlohmann::json;
using pfcp_core::IeType;
using pfcp_core::MessageType;
using Octets = std::vector<std::uint8_t>;
namespace bc = ngap::broadcast;
namespace n4 = pfcp_core::mbs;

// Rules of a session: a PDR and a QER with the same ID for each rule of the policy, and these.
namespace {

constexpr std::uint32_t kFar = 1;
constexpr std::uint32_t kUrr = 1;
constexpr std::uint32_t kAllFlows = 0x10000;     // QER of the Session-AMBR
constexpr std::size_t kStationsInAMessage = 30;  // so that it is one datagram
constexpr std::uint32_t kLastPrecedence = 65535; // of a rule without one

void put(Octets& out, IeType type, const Octets& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}
const pfcp_core::Ie* find(const std::vector<pfcp_core::Ie>& ies, IeType type) {
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
}
Octets grouped(IeType type, const Octets& value) {
    Octets out;
    put(out, type, value);
    return out;
}
pfcp_core::Cause cause_of(const std::vector<pfcp_core::Ie>& ies) {
    const auto* cause = find(ies, IeType::Cause);
    return (cause != nullptr ? pfcp_core::decode_cause(cause->value) : std::nullopt)
        .value_or(pfcp_core::Cause::RequestRejected);
}

// The IPv4 address of a transport layer address of TS 38.413 9.3.2.4, in hexadecimal: 4 octets, or
// 20 with an IPv6 address after it.
std::optional<Ipv4> transport_address(const std::string& hex) {
    if (hex.size() != 8 && hex.size() != 40) {
        return std::nullopt;
    }
    Ipv4 out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>(std::stoul(hex.substr(2 * i, 2), nullptr, 16));
    }
    return out;
}

// The data comes through a tunnel, or from the group that the session is named after.
bool has_tunnel(const json& session) {
    return session.value("ingressTunAddrReq", false);
}

Octets qer(std::uint32_t id, std::uint64_t kbps, std::optional<int> qfi) {
    Octets out;
    put(out, IeType::QerId, pfcp_core::encode_qer_id(id));
    put(out, IeType::GateStatus, pfcp_core::encode_gate_status({}));
    put(out, IeType::Mbr, pfcp_core::encode_mbr({.ul_kbps = 0, .dl_kbps = kbps}));
    if (qfi.has_value()) {
        put(out, IeType::Qfi, pfcp_core::encode_qfi(static_cast<std::uint8_t>(*qfi)));
        put(out, IeType::QerControlIndications, n4::encode_insert_sequence_numbers());
    }
    return out;
}
std::uint64_t kbps_of(const json& holder, const char* name) { // BitRate; rounded up
    return holder.contains(name)
               ? (mbs_policy::bits_per_second(holder.at(name)).value_or(0) + 999) / 1000
               : 0;
}

} // namespace

struct UserPlane::Wanted {
    n4::Control who;
    // By name: {"precedence", "filters", "qfi", "kbps"}.
    std::map<std::string, json> rules;
    std::uint64_t kbps = 0; // all flows
    // By base station: {"teid", "address"}.
    std::map<std::string, json> stations;

    Octets pdr(std::uint16_t id, const json& rule, const json& tunnel) const {
        Octets pdi;
        put(pdi,
            IeType::SourceInterface,
            pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Core));
        if (who.join) {
            put(pdi, IeType::IpMulticastAddressingInfo, n4::encode(*who.session.ssm));
        } else {
            n4::LocalIngressTunnel in{.choose = tunnel.is_null()};
            if (!in.choose) {
                in.port = tunnel.at("port").get<std::uint16_t>();
                in.address = ipv4_of(tunnel.at("address")).value();
            }
            put(pdi, IeType::LocalIngressTunnel, n4::encode(in));
        }
        for (const auto& text : rule.at("filters")) {
            pfcp_core::SdfFilter filter;
            filter.flow_description = text.get<std::string>();
            put(pdi, IeType::SdfFilter, pfcp_core::encode_sdf_filter(filter));
        }
        Octets out;
        put(out, IeType::PdrId, pfcp_core::encode_pdr_id(id));
        put(out, IeType::Precedence, pfcp_core::encode_precedence(rule.at("precedence")));
        put(out, IeType::Pdi, pdi);
        put(out, IeType::FarId, pfcp_core::encode_far_id(kFar));
        put(out, IeType::UrrId, pfcp_core::encode_urr_id(kUrr));
        put(out, IeType::QerId, pfcp_core::encode_qer_id(id));
        put(out, IeType::QerId, pfcp_core::encode_qer_id(kAllFlows));
        return out;
    }
};

UserPlane::UserPlane(nf_config::StateMap& kept,
                     Settings settings,
                     N4mb& upf,
                     Sessions& sessions,
                     Nodes nodes,
                     Ended ended)
    : kept_(kept), sessions_(sessions), upf_(upf), nodes_(std::move(nodes)),
      ended_(std::move(ended)), settings_(settings) {
    for (const auto& [ref, text] : kept_.load()) {
        units_[ref] = json::parse(text);
    }
}

void UserPlane::set(Settings settings) {
    const std::lock_guard lock(mutex_);
    settings_ = settings;
}
bool UserPlane::connected() const {
    const std::lock_guard lock(mutex_);
    return connected_;
}
std::optional<std::uint64_t> UserPlane::sent(const std::string& ref) const {
    const std::lock_guard lock(mutex_);
    const auto it = units_.find(ref);
    return it != units_.end() ? std::optional(it->second.at("octets").get<std::uint64_t>())
                              : std::nullopt;
}
void UserPlane::keep(const std::string& ref) {
    kept_.put(ref, units_.at(ref).dump());
}

std::optional<UserPlane::Wanted> UserPlane::wanted(const std::string& ref,
                                                   const std::map<std::string, json>& all) const {
    const auto& kept = all.at(ref);
    const auto& session = kept.at("session");
    const auto& id = session.at("mbsSessionId");
    Wanted out;
    if (!has_tunnel(session)) {
        const auto ssm = id.value("ssm", json::object());
        const auto v4 = [&ssm](const char* name) {
            return ipv4_of(ssm.value(name, json::object()).value("ipv4Addr", ""));
        };
        const auto source = v4("sourceIpAddr");
        const auto destination = v4("destIpAddr");
        if (!source.has_value() || !destination.has_value()) {
            return std::nullopt; // nobody said where its data comes from
        }
        out.who.session.ssm = n4::Ssm{.source = *source, .destination = *destination};
        out.who.join = true;
    }
    const auto& tmgi = kept.at("tmgi");
    out.who.session.tmgi = n4::tmgi_octets(
        tmgi.at("mbsServiceId"), tmgi.at("plmnId").at("mcc"), tmgi.at("plmnId").at("mnc"));
    if (kept.contains("areaSessionId")) {
        out.who.area_session = kept.at("areaSessionId").get<std::uint16_t>();
    }
    // The QFIs as the base stations have them: of all areas of the service together.
    bc::QosFlow standard;
    {
        const std::lock_guard lock(mutex_);
        standard = settings_.standard;
    }
    std::vector<bc::QosFlow> flows;
    for (const auto& [other_ref, other] : in_order(all)) {
        if (other.at("tmgi") == tmgi &&
            other.at("session").at("serviceType") == session.at("serviceType")) {
            add_flows(other.at("policy").at("decision"), standard, flows);
        }
    }
    const auto qfi_of = [&flows](bc::QosFlow flow) {
        const auto it = std::ranges::find_if(flows, [&flow](const auto& one) {
            flow.id = one.id;
            return one == flow;
        });
        return it == flows.end() ? 1 : static_cast<int>(it->id);
    };
    const auto& decision = kept.at("policy").at("decision");
    const auto pcc =
        decision.is_object() ? decision.value("mbsPccRules", json::object()) : json::object();
    for (const auto& [name, rule] : pcc.items()) {
        if (rule.is_null()) {
            continue;
        }
        const auto names = rule.value("refMbsQosDec", json::array());
        const auto qos = names.empty() ? json::object()
                                       : decision.value("mbsQosDecs", json::object())
                                             .value(names.at(0).get<std::string>(), json::object());
        out.rules[name] = {{"precedence", rule.value("precedence", kLastPrecedence)},
                           {"filters", rule.value("mbsDlIpFlowInfo", json::array())},
                           {"qfi", qfi_of(qos.empty() ? standard : flow_of(qos))},
                           {"kbps", kbps_of(qos, "mbrDl")}};
    }
    if (out.rules.empty()) {
        out.rules["all"] = {{"precedence", kLastPrecedence},
                            {"filters", json::array()},
                            {"qfi", qfi_of(standard)},
                            {"kbps", 0}};
    }
    out.kbps = decision.is_object() ? kbps_of(decision, "authMbsSessAmbr") : 0;
    if (session.at("serviceType") == "BROADCAST") {
        const auto nodes = nodes_(tmgi); // it has a lock of its own
        for (const auto& [station, node] : nodes.items()) {
            for (const auto& tunnel : node.at("tunnels")) {
                if (tunnel.value("areaSessionId", 0) != kept.value("areaSessionId", 0)) {
                    continue;
                }
                const auto address = transport_address(tunnel.at("address"));
                if (!address.has_value()) {
                    spdlog::warn("mbsmf: base station {} has no IPv4 address for the data",
                                 station);
                    continue;
                }
                out.stations[station] = {{"teid", tunnel.at("teid")},
                                         {"address", text_of(*address)}};
            }
        }
    }
    return out;
}

// With `working_`.
std::optional<std::string> UserPlane::association(Time now, bool at_once) {
    bool check = false;
    bool any = false;
    {
        const std::lock_guard lock(mutex_);
        check = now - checked_ >= settings_.check || (at_once && !connected_);
        any =
            std::ranges::any_of(units_, [](const auto& unit) { return unit.second.at("up") != 0; });
        if (!connected_ && !check && checked_ != Time{}) {
            return std::nullopt; // not each second
        }
        if (check) {
            checked_ = now;
        }
    }
    auto upf = upf_.association(check, any);
    const std::lock_guard lock(mutex_);
    if (connected_ && !upf.has_value()) {
        spdlog::error("mbsmf: there is no MB-UPF: broadcasts have no data");
    }
    connected_ = upf.has_value();
    return upf;
}

// With `working_`.
std::optional<Refusal> UserPlane::establish(const std::string& ref,
                                            const Wanted& wanted,
                                            const std::string& upf,
                                            Time now) {
    json unit;
    {
        const std::lock_guard lock(mutex_);
        const auto it = units_.find(ref);
        if (it != units_.end()) {
            unit = it->second;
        } else {
            static thread_local std::mt19937_64 random{std::random_device{}()};
            unit = {{"cp", (random() >> 1U) | 1U}, {"octets", 0}, {"tunnel", nullptr}};
        }
    }
    const auto before = unit.at("tunnel");
    auto who = wanted.who;
    for (const bool again : {true, false}) {
        if (again && before.is_null()) {
            continue;
        }
        who.restore = again; // TS 23.527 8.2.2: with the tunnel that the application knows
        Octets ies;
        put(ies, IeType::NodeId, pfcp_core::encode_node_id_ipv4(upf_.own()));
        put(ies,
            IeType::FSeid,
            pfcp_core::encode_f_seid_ipv4({unit.at("cp").get<std::uint64_t>(), upf_.own()}));
        put(ies, IeType::MbsSessionN4mbControlInformation, n4::encode(who));
        auto rules = json::object();
        std::uint16_t next = 1;
        for (const auto& [name, rule] : wanted.rules) {
            put(ies, IeType::CreatePdr, wanted.pdr(next, rule, again ? before : json()));
            put(ies, IeType::CreateQer, qer(next, rule.at("kbps"), rule.at("qfi").get<int>()));
            rules[std::to_string(next++)] = {{"name", name}, {"rule", rule}};
        }
        put(ies, IeType::CreateQer, qer(kAllFlows, wanted.kbps, std::nullopt));
        Octets far;
        put(far, IeType::FarId, pfcp_core::encode_far_id(kFar));
        put(far, IeType::ApplyAction, pfcp_core::encode_apply_action_drop()); // 5.34.2.2
        put(ies, IeType::CreateFar, far);
        Octets urr;
        put(urr, IeType::UrrId, pfcp_core::encode_urr_id(kUrr));
        put(urr, IeType::MeasurementMethod, pfcp_core::encode_measurement_method_volume());
        put(urr, IeType::ReportingTriggers, {0, 0}); // only when it is asked
        put(ies, IeType::CreateUrr, urr);

        const auto answer = upf_.ask(MessageType::SessionEstablishmentRequest, 0, ies);
        if (!answer.has_value()) {
            return Refusal{
                .status = 504, .cause = "TIMED_OUT_REQUEST", .why = "the MB-UPF does not answer"};
        }
        const auto cause = cause_of(*answer);
        if (cause == pfcp_core::Cause::RestorationFailure) {
            continue;
        }
        const auto* seid_ie = find(*answer, IeType::FSeid);
        const auto seid =
            seid_ie != nullptr ? pfcp_core::decode_f_seid_ipv4(seid_ie->value) : std::nullopt;
        if (cause != pfcp_core::Cause::RequestAccepted || !seid.has_value()) {
            return Refusal{.status = 500,
                           .cause = "INSUFFICIENT_RESOURCES",
                           .why = "the MB-UPF does not take the session, PFCP cause " +
                                  std::to_string(static_cast<int>(cause))};
        }
        unit["tunnel"] = nullptr;
        if (const auto* created = find(*answer, IeType::CreatedPdr); created != nullptr) {
            const auto inside = pfcp_core::decode_ies(created->value);
            const auto* in =
                inside.has_value() ? find(*inside, IeType::LocalIngressTunnel) : nullptr;
            if (const auto tunnel =
                    in != nullptr ? n4::decode_local_ingress_tunnel(in->value) : std::nullopt) {
                unit["tunnel"] = {{"address", text_of(tunnel->address)}, {"port", tunnel->port}};
            }
        }
        unit["up"] = seid->seid;
        unit["upf"] = upf;
        unit["rules"] = std::move(rules);
        unit["next"] = next;
        unit["kbps"] = wanted.kbps;
        unit["stations"] = json::object();
        unit["next_station"] = 1;
        unit["refused"] = nullptr;
        {
            const std::lock_guard lock(mutex_);
            units_[ref] = unit;
            keep(ref);
        }
        spdlog::info("mbsmf: the MB-UPF takes the data of session {}{}",
                     ref,
                     unit.at("tunnel").is_null()
                         ? ""
                         : " at " + unit.at("tunnel").at("address").get<std::string>() + ":" +
                               std::to_string(unit.at("tunnel").at("port").get<int>()));
        if (!before.is_null() && unit.at("tunnel") != before) {
            sessions_.ingress(ref, unit.at("tunnel"), now);
        }
        return std::nullopt;
    }
    return Refusal{.status = 500,
                   .cause = "INSUFFICIENT_RESOURCES",
                   .why = "the MB-UPF has no tunnel for the session"};
}

void UserPlane::lost(const std::string& ref, const std::string& why) {
    spdlog::warn("mbsmf: the data of session {}: {}", ref, why);
    const std::lock_guard lock(mutex_);
    if (const auto it = units_.find(ref); it != units_.end()) {
        it->second["up"] = 0;
        keep(ref);
    }
}

// With `working_`.
void UserPlane::change(const std::string& ref, const Wanted& wanted) {
    json unit;
    {
        const std::lock_guard lock(mutex_);
        unit = units_.at(ref);
    }
    const auto seid = unit.at("up").get<std::uint64_t>();
    const auto ask = [&](const Octets& ies) {
        const auto answer = upf_.ask(MessageType::SessionModificationRequest, seid, ies);
        if (!answer.has_value()) { // what it did is not known: all again
            lost(ref, "the MB-UPF does not answer");
            return false;
        }
        if (const auto cause = cause_of(*answer); cause != pfcp_core::Cause::RequestAccepted) {
            lost(ref,
                 "the MB-UPF refuses a change, PFCP cause " +
                     std::to_string(static_cast<int>(cause)));
            return false;
        }
        const std::lock_guard lock(mutex_);
        units_[ref] = unit;
        keep(ref);
        return true;
    };

    // The rules: those that stay keep their numbering of packets.
    Octets ies;
    std::set<std::string> there;
    for (const auto& [id, one] : json(unit.at("rules")).items()) {
        const auto it = wanted.rules.find(one.at("name").get<std::string>());
        if (it != wanted.rules.end() && it->second == one.at("rule")) {
            there.insert(it->first);
            continue;
        }
        const auto number = static_cast<std::uint16_t>(std::stoul(id));
        put(ies, IeType::RemovePdr, grouped(IeType::PdrId, pfcp_core::encode_pdr_id(number)));
        put(ies, IeType::RemoveQer, grouped(IeType::QerId, pfcp_core::encode_qer_id(number)));
        unit["rules"].erase(id);
    }
    for (const auto& [name, rule] : wanted.rules) {
        if (there.contains(name)) {
            continue;
        }
        const auto id = unit.at("next").get<std::uint16_t>();
        unit["next"] = id == 65535 ? 1 : id + 1;
        put(ies, IeType::CreatePdr, wanted.pdr(id, rule, unit.at("tunnel")));
        put(ies, IeType::CreateQer, qer(id, rule.at("kbps"), rule.at("qfi").get<int>()));
        unit["rules"][std::to_string(id)] = {{"name", name}, {"rule", rule}};
    }
    if (unit.at("kbps") != wanted.kbps) {
        put(ies, IeType::UpdateQer, qer(kAllFlows, wanted.kbps, std::nullopt));
        unit["kbps"] = wanted.kbps;
    }
    if (!ies.empty() && !ask(ies)) {
        return;
    }

    // The base stations.
    std::vector<std::pair<IeType, Octets>> changes;
    for (const auto& [station, one] : json(unit.at("stations")).items()) {
        const auto it = wanted.stations.find(station);
        if (it != wanted.stations.end() && it->second == one.at("to")) {
            continue;
        }
        changes.emplace_back(IeType::RemoveMbsUnicastParameters,
                             n4::encode_remove_station(one.at("id").get<std::uint16_t>()));
        unit["stations"].erase(station);
    }
    for (const auto& [station, to] : wanted.stations) {
        if (unit.at("stations").contains(station)) {
            continue;
        }
        const auto id = unit.at("next_station").get<std::uint16_t>();
        unit["next_station"] = id == 65535 ? 1 : id + 1;
        changes.emplace_back(IeType::AddMbsUnicastParameters,
                             n4::encode(n4::Station{.id = id,
                                                    .teid = to.at("teid").get<std::uint32_t>(),
                                                    .address = ipv4_of(to.at("address")).value()}));
        unit["stations"][station] = {{"id", id}, {"to", to}};
    }
    const auto all_stations = unit.at("stations");
    for (std::size_t at = 0; at < changes.size(); at += kStationsInAMessage) {
        Octets far;
        put(far, IeType::FarId, pfcp_core::encode_far_id(kFar));
        put(far,
            IeType::ApplyAction,
            all_stations.empty() ? pfcp_core::encode_apply_action_drop()
                                 : n4::encode_apply_action_unicast());
        const auto end = std::min(changes.size(), at + kStationsInAMessage);
        for (std::size_t i = at; i < end; ++i) {
            put(far, changes[i].first, changes[i].second);
        }
        if (!ask(grouped(IeType::UpdateFar, far))) {
            return;
        }
    }
    if (!changes.empty()) {
        spdlog::info(
            "mbsmf: the data of session {} goes to {} base stations", ref, all_stations.size());
    }
}

namespace {
std::uint64_t volume_of(const std::vector<pfcp_core::Ie>& ies, IeType report) {
    const auto* one = find(ies, report);
    const auto inside = one != nullptr ? pfcp_core::decode_ies(one->value) : std::nullopt;
    const auto* volume = inside.has_value() ? find(*inside, IeType::VolumeMeasurement) : nullptr;
    return volume != nullptr ? pfcp_core::decode_volume_total(volume->value).value_or(0) : 0;
}
} // namespace

// With `working_`.
void UserPlane::count(const std::string& ref) {
    std::uint64_t seid = 0;
    {
        const std::lock_guard lock(mutex_);
        seid = units_.at(ref).at("up").get<std::uint64_t>();
    }
    const auto answer =
        upf_.ask(MessageType::SessionModificationRequest,
                 seid,
                 grouped(IeType::QueryUrr, grouped(IeType::UrrId, pfcp_core::encode_urr_id(kUrr))));
    if (!answer.has_value() || cause_of(*answer) != pfcp_core::Cause::RequestAccepted) {
        lost(ref, "the MB-UPF does not say what was sent");
        return;
    }
    const auto more = volume_of(*answer, IeType::UsageReportSessionModification);
    const std::lock_guard lock(mutex_);
    auto& unit = units_.at(ref);
    unit["octets"] = unit.at("octets").get<std::uint64_t>() + more;
    keep(ref);
}

// With `working_`.
void UserPlane::end(const std::string& ref) {
    json unit;
    {
        const std::lock_guard lock(mutex_);
        unit = units_.at(ref);
    }
    auto octets = unit.at("octets").get<std::uint64_t>();
    if (const auto seid = unit.at("up").get<std::uint64_t>(); seid != 0) {
        if (const auto answer = upf_.ask(MessageType::SessionDeletionRequest, seid, {})) {
            octets += volume_of(*answer, IeType::UsageReportSessionDeletion);
        } else {
            return; // in the next round
        }
    }
    ended_(ref, octets);
    const std::lock_guard lock(mutex_);
    units_.erase(ref);
    kept_.remove(ref);
}

tl::expected<json, Refusal> UserPlane::open(const std::string& ref, Time now) {
    const auto all = sessions_.all();
    const std::lock_guard working(working_);
    if (!all.contains(ref)) {
        return json();
    }
    const auto want = wanted(ref, all);
    if (!want.has_value()) {
        return json();
    }
    const auto upf = association(now, true);
    if (!upf.has_value()) {
        return tl::unexpected(Refusal{.status = 500,
                                      .cause = "INSUFFICIENT_RESOURCES",
                                      .why = "there is no MB-UPF for the data of the session"});
    }
    bool there = false; // the thread of run() can have been faster
    {
        const std::lock_guard lock(mutex_);
        there = units_.contains(ref) && units_.at(ref).at("up") != 0;
    }
    if (!there) {
        if (const auto refusal = establish(ref, *want, *upf, now); refusal.has_value()) {
            return tl::unexpected(*refusal);
        }
    }
    const std::lock_guard lock(mutex_);
    const auto& tunnel = units_.at(ref).at("tunnel");
    return tunnel.is_null() ? json()
                            : json::array({{{"ipv4Addr", tunnel.at("address")},
                                            {"portNumber", tunnel.at("port")}}});
}

void UserPlane::step(Time now) {
    const std::lock_guard working(working_);
    const auto all = sessions_.all();
    std::set<std::string> refs;
    bool counts = false;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [ref, unit] : units_) {
            refs.insert(ref);
        }
        counts = now - counted_ >= settings_.count;
    }
    std::map<std::string, Wanted> want;
    for (const auto& [ref, kept] : all) {
        if (auto one = wanted(ref, all)) {
            want.emplace(ref, *std::move(one));
        }
    }
    if (refs.empty() && want.empty()) {
        return; // an MB-SMF without data has no need of a UPF
    }
    const auto upf = association(now, false);
    if (!upf.has_value()) {
        return;
    }
    for (const auto& ref : refs) {
        if (!want.contains(ref)) {
            end(ref);
        }
    }
    for (const auto& [ref, one] : want) {
        bool there = false;
        {
            const std::lock_guard lock(mutex_);
            const auto it = units_.find(ref);
            there = it != units_.end() && it->second.at("up") != 0 && it->second.at("upf") == *upf;
        }
        if (!there) {
            if (const auto refusal = establish(ref, one, *upf, now); refusal.has_value()) {
                spdlog::warn("mbsmf: the data of session {}: {}", ref, refusal->why);
                continue;
            }
        } else if (counts) {
            count(ref);
        }
        change(ref, one);
    }
    if (counts) {
        const std::lock_guard lock(mutex_);
        counted_ = now;
    }
}

void UserPlane::wake() {
    {
        const std::lock_guard lock(mutex_);
        awake_ = true;
    }
    woken_.notify_all();
}

void UserPlane::run(const std::stop_token& stop, std::chrono::milliseconds interval) {
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(mutex_);
            woken_.wait_for(lock, stop, interval, [this] { return awake_; });
            awake_ = false;
        }
        if (stop.stop_requested()) {
            return;
        }
        try {
            step(std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
        } catch (const std::exception& e) {
            spdlog::error("mbsmf: the user plane: {}", e.what());
        }
    }
}

} // namespace mbsmf
