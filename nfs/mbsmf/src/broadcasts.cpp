#include "broadcasts.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_service.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <utility>

#include "mbs_policy/decision.hpp"
#include "ngap_core/broadcast.hpp"

namespace mbsmf {
namespace {

using nlohmann::json;
namespace bc = ::ngap::broadcast;
using Bytes = std::vector<std::uint8_t>;

constexpr const char* kService = "namf-mbs-bc";

std::string lower(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}
std::string hex(const Bytes& bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (const auto byte : bytes) {
        out += kDigits[byte >> 4];
        out += kDigits[byte & 0xF];
    }
    return out;
}
Bytes bytes_of(const std::string& text) {
    Bytes out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoul(text.substr(i, 2), nullptr, 16)));
    }
    return out;
}

// A TMGI as a text that can be in an address.
std::string unit_of(const json& tmgi) {
    return lower(tmgi.at("plmnId").at("mcc").get<std::string>() + "-" +
                 tmgi.at("plmnId").at("mnc").get<std::string>() + "-" +
                 tmgi.at("mbsServiceId").get<std::string>());
}
std::string key_of_tai(const json& tai) {
    return lower(tai.at("plmnId").at("mcc").get<std::string>() + "-" +
                 tai.at("plmnId").at("mnc").get<std::string>() + "-" +
                 tai.at("tac").get<std::string>());
}
std::set<std::string> tais_of(const json& area) { // MbsServiceArea
    std::set<std::string> out;
    for (const auto& tai : area.value("taiList", json::array())) {
        out.insert(key_of_tai(tai));
    }
    for (const auto& one : area.value("ncgiList", json::array())) {
        out.insert(key_of_tai(one.at("tai")));
    }
    return out;
}

// The flows of an MbsPolicyDecision, added to `out` with QFIs of their own.
void add_flows(const json& decision, std::vector<bc::QosFlow>& out) {
    if (!decision.is_object()) {
        return;
    }
    for (const auto& [name, qos] : decision.value("mbsQosDecs", json::object()).items()) {
        bc::QosFlow flow{.five_qi = static_cast<std::uint8_t>(qos.value("5qi", 9))};
        if (qos.contains("arp")) {
            const auto& arp = qos.at("arp");
            flow.priority = static_cast<std::uint8_t>(arp.at("priorityLevel").get<int>());
            flow.may_preempt = arp.at("preemptCap") == "MAY_PREEMPT";
            flow.preemptable = arp.at("preemptVuln") == "PREEMPTABLE";
        }
        if (qos.contains("gbrDl")) {
            flow.guaranteed = mbs_policy::bits_per_second(qos.at("gbrDl")).value_or(0);
            flow.most = qos.contains("mbrDl")
                            ? mbs_policy::bits_per_second(qos.at("mbrDl")).value_or(0)
                            : flow.guaranteed;
        }
        if (qos.contains("averWindow")) {
            flow.window_ms = qos.at("averWindow").get<std::uint16_t>();
        }
        flow.id = 0;                                     // not in the comparison
        if (std::ranges::find(out, flow) == out.end()) { // the areas of a service share them
            out.push_back(flow);
        }
    }
}

json tunnels_of(const Bytes& transfer) {
    auto out = json::array();
    const auto tunnels = bc::read_tunnels(transfer);
    if (!tunnels.has_value()) {
        spdlog::warn("mbsmf: the answer of a base station cannot be read");
        return out;
    }
    for (const auto& tunnel : *tunnels) {
        json one{{"address", hex(tunnel.address)}, {"teid", tunnel.teid}};
        if (tunnel.session.has_value()) {
            one["areaSessionId"] = *tunnel.session;
        }
        out.push_back(std::move(one));
    }
    return out;
}

} // namespace

std::optional<Parts> read_parts(const std::string& content_type, const std::string& body) {
    Parts out;
    auto text = body;
    if (sbi_core::multipart::is_multipart_related(content_type)) {
        const auto parts = sbi_core::multipart::parse(content_type, body);
        if (!parts.has_value() || parts->empty()) {
            return std::nullopt;
        }
        text = parts->front().body;
        for (const auto& part : *parts) {
            if (part.content_id.has_value()) {
                out.binary[*part.content_id] = Bytes(part.body.begin(), part.body.end());
            }
        }
    }
    out.data = json::parse(text, nullptr, false);
    return out.data.is_object() ? std::optional(std::move(out)) : std::nullopt;
}

Broadcasts::Broadcasts(nf_config::StateMap& kept,
                       Settings settings,
                       Sessions& sessions,
                       std::string nrf_base,
                       std::string self_base,
                       Send send,
                       Post post)
    : kept_(kept), sessions_(sessions), nrf_base_(std::move(nrf_base)),
      self_base_(std::move(self_base)), send_(std::move(send)), post_(std::move(post)),
      settings_(std::move(settings)) {
    for (const auto& [unit, text] : kept_.load()) {
        units_[unit] = json::parse(text);
    }
}

void Broadcasts::set(Settings settings) {
    {
        const std::lock_guard lock(mutex_);
        settings_ = std::move(settings);
        tries_.clear();
    }
    wake();
}

void Broadcasts::wake() {
    {
        const std::lock_guard lock(mutex_);
        awake_ = true;
    }
    woken_.notify_all();
}

void Broadcasts::run(const std::stop_token& stop, std::chrono::milliseconds interval) {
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
        } catch (const std::exception& e) { // one that cannot be used must not end the others
            spdlog::error("mbsmf: broadcasting: {}", e.what());
        }
    }
}

std::map<std::string, Broadcasts::Wanted> Broadcasts::wanted(Time now) const {
    Settings settings;
    {
        const std::lock_guard lock(mutex_);
        settings = settings_;
    }
    struct Making {
        Wanted wanted;
        std::vector<bc::QosFlow> flows;
        std::set<std::string> frequency_areas;
    };
    std::map<std::string, Making> making;
    // By area number, so that a new area does not number the flows on the air anew.
    const auto sessions = sessions_.all();
    std::multimap<int, std::pair<std::string, json>> ordered;
    for (const auto& [ref, kept] : sessions) {
        ordered.emplace(kept.value("areaSessionId", 0), std::pair{ref, kept});
    }
    for (const auto& [number, entry] : ordered) {
        const auto& [ref, kept] = entry;
        const auto& session = kept.at("session");
        if (session.at("serviceType") != "BROADCAST") {
            continue;
        }
        if (session.contains("startTime")) {
            const auto begins =
                sbi_core::parse_rfc3339_to_time_t(session.at("startTime").get<std::string>());
            if (begins.has_value() && Time(std::chrono::seconds(*begins)) > now) {
                continue;
            }
        }
        auto area = session.value("mbsServiceArea", json::object());
        if (area.empty() && !settings.areas.empty()) {
            area["taiList"] = settings.areas;
        }
        if (area.empty()) { // TS 38.413 9.2.16.1: a base station must be told where
            spdlog::warn("mbsmf: session {} has no area and there are no service_areas: it is not "
                         "broadcast",
                         ref);
            continue;
        }
        auto& one = making[unit_of(kept.at("tmgi"))];
        one.wanted.refs.insert(ref);
        one.wanted.session_id = {{"tmgi", kept.at("tmgi")}};
        if (session.at("mbsSessionId").contains("nid")) {
            one.wanted.session_id["nid"] = session.at("mbsSessionId").at("nid");
        }
        if (one.wanted.snssai.is_null()) {
            one.wanted.snssai = session.value("snssai", settings.snssai);
        }
        one.wanted.tais.merge(tais_of(area));
        // TS 29.518 5.6.2.2: one context for all areas of a location dependent service.
        if (kept.contains("areaSessionId")) {
            one.wanted.context["area"]["mbsServiceAreaInfoList"].push_back(
                {{"areaSessionId", kept.at("areaSessionId")}, {"mbsServiceArea", area}});
        } else {
            one.wanted.context["area"]["mbsServiceArea"] = area;
        }
        add_flows(kept.at("policy").at("decision"), one.flows);
        for (const auto& id : session.value("mbsFsaIdList", json::array())) {
            one.frequency_areas.insert(id.get<std::string>());
        }
    }
    std::map<std::string, Wanted> out;
    for (auto& [unit, one] : making) {
        if (one.flows.empty()) {
            one.flows.push_back({.five_qi = static_cast<std::uint8_t>(settings.five_qi),
                                 .priority = static_cast<std::uint8_t>(settings.priority)});
        }
        bc::Wanted transfer{.flows = one.flows};
        std::uint8_t id = 0;
        for (auto& flow : transfer.flows) {
            flow.id = ++id;
        }
        for (const auto& fsa : one.frequency_areas) {
            transfer.frequency_areas.push_back(
                static_cast<std::uint32_t>(std::stoul(fsa, nullptr, 16)));
        }
        const auto n2 = bc::encode(transfer);
        if (n2.empty()) {
            spdlog::error("mbsmf: the quality of the broadcast {} cannot be told to a base station",
                          unit);
            continue;
        }
        one.wanted.context["n2"] = hex(n2);
        out.emplace(unit, std::move(one.wanted));
    }
    return out;
}

std::optional<std::vector<json>> Broadcasts::amfs() const {
    const auto resp = send_("GET",
                            nrf_base_ +
                                "/nnrf-disc/v1/nf-instances?target-nf-type=AMF"
                                "&requester-nf-type=MB_SMF&service-names=" +
                                kService,
                            "");
    const auto found =
        resp.has_value() && resp->status == 200 ? json::parse(resp->body, nullptr, false) : json();
    if (!found.is_object()) {
        spdlog::warn("mbsmf: the NRF does not say which AMFs there are");
        return std::nullopt;
    }
    std::vector<json> out;
    for (const auto& profile : found.value("nfInstances", json::array())) {
        const auto info = profile.value("amfInfo", json::object());
        json one{{"id", profile.at("nfInstanceId")}, {"tais", json::array()}};
        for (const auto& tai : info.value("taiList", json::array())) {
            one["tais"].push_back(key_of_tai(tai));
        }
        if (info.contains("taiRangeList")) { // the AMF says itself when it has none of the area
            one["tais"] = json::array();
        }
        for (const char* list : {"nfServiceList", "nfServices"}) {
            for (const auto& service : profile.value(list, json::array())) {
                if (service.value("serviceName", "") == kService && !one.contains("root")) {
                    if (auto root = sbi_core::nrf::service_api_root(profile, service)) {
                        one["root"] = *root;
                    }
                }
            }
        }
        if (one.contains("root")) {
            out.push_back(std::move(one));
        }
    }
    return out;
}

void Broadcasts::step(Time now) {
    const auto all = wanted(now);
    std::vector<std::string> over;
    std::vector<std::string> due;
    {
        const std::lock_guard lock(mutex_);
        for (const auto& [unit, state] : units_) {
            if (!all.contains(unit)) {
                over.push_back(unit);
            }
        }
        for (const auto& [unit, one] : all) {
            const auto last = tries_.find(unit);
            if (last == tries_.end() || last->second.context != one.context ||
                last->second.next <= now) {
                due.push_back(unit);
                const bool same = last != tries_.end() && last->second.context == one.context;
                tries_[unit] = {.context = one.context,
                                .next = now + settings_.retry,
                                .since = same ? last->second.since : now};
            }
        }
    }
    for (const auto& unit : over) {
        std::vector<std::string> at;
        {
            const std::lock_guard lock(mutex_);
            for (const auto& [amf, state] : units_.at(unit).at("amfs").items()) {
                at.push_back(amf);
            }
        }
        for (const auto& amf : at) {
            stop_at(unit, amf);
        }
        const std::lock_guard lock(mutex_);
        units_.erase(unit);
        tries_.erase(unit);
        kept_.remove(unit);
        spdlog::info("mbsmf: broadcast {} ended at {} AMFs", unit, at.size());
    }
    const auto found = due.empty() ? std::nullopt : amfs();
    for (const auto& unit : due) {
        const auto& one = all.at(unit);
        {
            const std::lock_guard lock(mutex_);
            if (!units_.contains(unit)) {
                units_[unit] = {{"amfs", json::object()}, {"nodes", json::object()}};
            }
        }
        json before;
        {
            const std::lock_guard lock(mutex_);
            before = units_.at(unit).at("amfs");
        }
        std::set<std::string> serving;
        for (const auto& amf : found.value_or(std::vector<json>{})) {
            const auto& tais = amf.at("tais");
            if (!tais.empty() && std::ranges::none_of(tais, [&](const json& tai) {
                    return one.tais.contains(tai.get<std::string>());
                })) {
                continue;
            }
            const auto id = amf.at("id").get<std::string>();
            serving.insert(id);
            if (!before.contains(id)) {
                start(unit, one, amf);
            }
        }
        for (const auto& [amf, state] : before.items()) {
            if (found.has_value() && !serving.contains(amf)) {
                stop_at(unit, amf); // another area, or an AMF that is no more
            } else if (state.at("has") != one.context || !state.at("lost").empty()) {
                change(unit, one, amf);
            }
        }
    }
    // Also what the AMFs have told since.
    for (const auto& [unit, one] : all) {
        {
            // A report of an AMF can be lost: its time is over then.
            const std::lock_guard lock(mutex_);
            const auto last = tries_.find(unit);
            if (last != tries_.end() &&
                now - last->second.since > settings_.response + std::chrono::seconds(5)) {
                for (auto& state : units_.at(unit).at("amfs")) {
                    state["done"] = true;
                }
            }
        }
        tell(unit, one.refs, now);
    }
}

void Broadcasts::start(const std::string& unit, const Wanted& wanted, const json& amf) {
    const auto id = amf.at("id").get<std::string>();
    const auto root = amf.at("root").get<std::string>();
    std::chrono::seconds response{0};
    {
        const std::lock_guard lock(mutex_); // before the AMF: its news can be faster
        units_.at(unit)["amfs"][id] = {
            {"at", ""}, {"has", wanted.context}, {"done", false}, {"lost", json::array()}};
        response = settings_.response;
    }
    json data = wanted.context.at("area");
    data["mbsSessionId"] = wanted.session_id;
    data["snssai"] = wanted.snssai;
    data["n2MbsSmInfo"] = {{"ngapIeType", "MBS_SES_REQ"}, {"ngapData", {{"contentId", "n2"}}}};
    data["notifyUri"] = self_base_ + "/nmbsmf-callback/v1/broadcast-status/" + unit + "/" + id;
    data["maxResponseTime"] = response.count();
    const auto resp = post_(root + "/" + kService + "/v1/mbs-contexts",
                            data,
                            bytes_of(wanted.context.at("n2").get<std::string>()));
    const auto status = resp.has_value() ? static_cast<int>(resp->status) : 0;
    const std::lock_guard lock(mutex_);
    auto& state = units_.at(unit);
    if (status != 201 || !resp->headers.contains("location")) {
        const auto problem = resp.has_value() ? json::parse(resp->body, nullptr, false) : json();
        spdlog::warn("mbsmf: AMF {} did not start broadcast {} (status={}): {}",
                     id,
                     unit,
                     status,
                     problem.is_object() ? problem.value("detail", "") : "");
        forget(state, id);
        keep(unit);
        return;
    }
    if (!state.at("amfs").contains(id)) { // released again meanwhile
        return;
    }
    const auto& at = resp->headers.find("location")->second;
    state["amfs"][id]["at"] = at.starts_with('/') ? root + at : at;
    const auto type = resp->headers.find("content-type");
    if (const auto answer =
            read_parts(type == resp->headers.end() ? "" : type->second, resp->body)) {
        take(state, id, *answer);
    }
    keep(unit);
    spdlog::info("mbsmf: broadcast {} started at AMF {}, {} base stations until now",
                 unit,
                 id,
                 state.at("nodes").size());
}

void Broadcasts::change(const std::string& unit, const Wanted& wanted, const std::string& amf) {
    json before;
    std::chrono::seconds response{0};
    {
        const std::lock_guard lock(mutex_);
        auto& state = units_.at(unit).at("amfs");
        if (!state.contains(amf)) {
            return;
        }
        before = state.at(amf);
        state[amf]["has"] = wanted.context;
        state[amf]["lost"] = json::array();
        if (before.at("has") != wanted.context) {
            state[amf]["done"] = false;
        }
        response = settings_.response;
    }
    const bool other = before.at("has") != wanted.context;
    const bool other_n2 = before.at("has").at("n2") != wanted.context.at("n2");
    const auto ask = [&](json data, bool with_n2) {
        data["maxResponseTime"] = response.count();
        if (with_n2) {
            data["n2MbsSmInfo"] = {{"ngapIeType", "MBS_SES_REQ"},
                                   {"ngapData", {{"contentId", "n2"}}}};
        }
        const auto resp =
            post_(before.at("at").get<std::string>() + "/update",
                  data,
                  with_n2 ? bytes_of(wanted.context.at("n2").get<std::string>()) : Bytes{});
        const auto status = resp.has_value() ? static_cast<int>(resp->status) : 0;
        const std::lock_guard lock(mutex_);
        auto& state = units_.at(unit);
        if (!state.at("amfs").contains(amf)) {
            return;
        }
        if (status == 404) { // it has lost the session: started again in the next round
            forget(state, amf);
            tries_.erase(unit);
            awake_ = true;
        } else if (status != 200 && status != 204) {
            spdlog::warn(
                "mbsmf: AMF {} did not change broadcast {} (status={})", amf, unit, status);
            state["amfs"][amf]["has"] = before.at("has"); // tried again
            state["amfs"][amf]["done"] = before.at("done");
        } else if (status == 200) {
            const auto type = resp->headers.find("content-type");
            if (const auto answer =
                    read_parts(type == resp->headers.end() ? "" : type->second, resp->body)) {
                take(state, amf, *answer);
            }
        }
        keep(unit);
    };
    if (other) {
        auto data = before.at("has").value("area", json()) == wanted.context.at("area")
                        ? json::object()
                        : wanted.context.at("area");
        ask(std::move(data), other_n2);
    }
    if (!before.at("lost").empty()) { // TS 23.247 7.3.6: after some time again
        ask({{"ranIdList", before.at("lost")}}, true);
    }
}

void Broadcasts::stop_at(const std::string& unit, const std::string& amf) {
    std::string at;
    {
        const std::lock_guard lock(mutex_);
        auto& state = units_.at(unit);
        at = state.at("amfs").at(amf).at("at").get<std::string>();
        forget(state, amf);
        keep(unit);
    }
    if (at.empty()) {
        return;
    }
    const auto resp = send_("DELETE", at, "");
    if (!resp.has_value() || (resp->status != 204 && resp->status != 404)) {
        spdlog::warn("mbsmf: AMF {} may still broadcast {} (status={})",
                     amf,
                     unit,
                     resp.has_value() ? resp->status : 0);
    }
}

void Broadcasts::forget(json& unit, const std::string& amf) {
    unit["amfs"].erase(amf);
    auto left = json::object();
    for (const auto& [key, node] : unit.at("nodes").items()) {
        if (node.at("amf") != amf) {
            left[key] = node;
        }
    }
    unit["nodes"] = std::move(left);
}

void Broadcasts::keep(const std::string& unit) {
    kept_.put(unit, units_.at(unit).dump());
}

void Broadcasts::take(json& unit, const std::string& amf, const Parts& answer) {
    for (const auto& info : answer.data.value("n2MbsSmInfoList", json::array())) {
        const auto& ran = info.value("ranId", json());
        const auto type = info.at("ngapIeType").get<std::string>();
        if (type == "MBS_SES_FAIL") {
            spdlog::warn("mbsmf: base station {} does not broadcast", ran.dump());
            continue;
        }
        const auto part = answer.binary.find(info.at("ngapData").at("contentId"));
        if (type == "MBS_SES_RSP" && part != answer.binary.end()) {
            unit["nodes"][lower(ran.dump())] = {
                {"ran", ran}, {"amf", amf}, {"tunnels", tunnels_of(part->second)}};
        }
    }
    auto& state = unit["amfs"][amf];
    for (const auto& event : answer.data.value("operationEvents", json::array())) {
        for (const auto& failure : event.value("ngranFailureEventList", json::array())) {
            const auto& ran = failure.at("ngranId");
            spdlog::warn("mbsmf: base station {}: {}",
                         ran.dump(),
                         failure.at("ngranFailureIndication").get<std::string>());
            unit["nodes"].erase(lower(ran.dump()));
            state["lost"].push_back(ran);
        }
    }
    if (answer.data.contains("operationStatus")) {
        state["done"] = true;
    }
}

bool Broadcasts::notified(const std::string& unit, const std::string& amf, const Parts& news) {
    {
        const std::lock_guard lock(mutex_);
        const auto it = units_.find(unit);
        if (it == units_.end() || !it->second.at("amfs").contains(amf)) {
            return false;
        }
        take(it->second, amf, news);
        if (news.data.value("releasedInd", false)) { // all its base stations gave it up
            forget(it->second, amf);
        }
        keep(unit);
    }
    wake();
    return true;
}

// "the MB-SMF may wait until it has received [...] the completion of the operation from each AMF"
// (TS 23.247 7.3.5). It is over when no AMF has it any longer.
void Broadcasts::tell(const std::string& unit, const std::set<std::string>& refs, Time now) {
    bool on = false;
    bool waiting = false;
    {
        const std::lock_guard lock(mutex_);
        const auto& states = units_.at(unit).at("amfs");
        on = !states.empty();
        waiting = std::ranges::any_of(states.items(), [](const auto& amf) {
            return !amf.value().at("done").template get<bool>();
        });
    }
    if (on && waiting) {
        return;
    }
    for (const auto& ref : refs) {
        sessions_.delivery(ref, on, now);
    }
}

std::size_t Broadcasts::base_stations() const {
    const std::lock_guard lock(mutex_);
    std::set<std::string> out;
    for (const auto& [unit, state] : units_) {
        for (const auto& [key, node] : state.at("nodes").items()) {
            out.insert(key);
        }
    }
    return out.size();
}

json Broadcasts::nodes(const json& tmgi) const {
    const std::lock_guard lock(mutex_);
    const auto it = units_.find(unit_of(tmgi));
    return it == units_.end() ? json::object() : it->second.at("nodes");
}

} // namespace mbsmf
