#include "core_subnet.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "TS28541_SliceNrm.hpp"
#include "mns_core/managed_function.hpp"
#include "mns_core/names.hpp"

namespace nssms {

using nlohmann::json;

namespace {

constexpr const char* kNsacf = "NsacfFunction";

const char* attribute_of(const std::string& function_class) {
    return function_class == kNsacf ? "nsacfInfoSnssai" : "pLMNInfoList";
}

// The S-NSSAI of an entry of a function's list; empty when it has none.
std::string slice_of_entry(const std::string& function_class, const json& entry) {
    const auto& info =
        function_class == kNsacf
            ? entry.value("SnssaiInfo", json::object()).value("plmnInfo", json::object())
            : entry;
    const auto snssai = info.value("snssai", json::object());
    return snssai.contains("sst") ? mns::text_of(snssai) : "";
}

// A valid profile's.
json core_part(const json& profile) {
    return profile.at("cNSliceSubnetProfile");
}

std::set<std::string> texts_in(const json& profile) {
    return mns::texts_of(profile.at("plmnInfoList"));
}

std::optional<std::int64_t> ues_of(const json& core) {
    if (!core.contains("maxNumberofUEs")) {
        return std::nullopt;
    }
    const auto& number = core.at("maxNumberofUEs");
    return number.value("3GPPNoOfUEs", std::int64_t{0}) +
           number.value("non3GPPNoOfUEs", std::int64_t{0});
}

std::optional<std::int64_t> sessions_of(const json& core) {
    return core.contains("maxNumberOfPDUSessions")
               ? std::optional(core.at("maxNumberOfPDUSessions").get<std::int64_t>())
               : std::nullopt;
}

double number(const json& object, const char* name) {
    return object.is_object() ? object.value(name, 0.0) : 0.0;
}

} // namespace

Settings parse_settings(const json& config) {
    const auto need = [](bool good, const std::string& what) {
        if (!good) {
            throw std::invalid_argument(what);
        }
    };
    Settings out;
    out.base_dn = config.value("base_dn", "");
    need(mns::is_dn(out.base_dn) && mns::class_of(out.base_dn) == "SubNetwork",
         "base_dn has to be the DN of a SubNetwork");
    out.plmn_id = config.value("plmn_id", json::object());
    need(out.plmn_id.contains("mcc") && out.plmn_id.contains("mnc"), "plmn_id needs mcc and mnc");
    std::set<std::string> seen;
    for (const auto& one : config.value("managed_functions", json::array())) {
        const ManagedFunction function{one.value("dn", ""), one.value("mns_root", "")};
        const auto object_class = mns::class_of(function.dn);
        need(mns::is_dn(function.dn) && (object_class == "NssfFunction" || object_class == kNsacf ||
                                         object_class == "AmfFunction"),
             "managed_functions: dn has to be of a NssfFunction, NsacfFunction or AmfFunction");
        need(function.mns_root.starts_with("https://"),
             "managed_functions: mns_root has to be an https address");
        need(seen.insert(function.dn).second, "managed_functions: " + function.dn + " twice");
        out.functions.push_back(function);
    }
    need(!out.functions.empty(), "managed_functions is empty");

    const auto given = config.value("capabilities", json::object());
    auto& can = out.capabilities;
    for (const auto& [name, value] : given.items()) {
        if (name == "dl_latency_ms") {
            can.dl_latency_ms = value.get<double>();
        } else if (name == "ul_latency_ms") {
            can.ul_latency_ms = value.get<double>();
        } else if (name == "dl_throughput_per_slice") {
            can.dl_throughput = json(value.get<sa5_gen::XLThpt>());
        } else if (name == "ul_throughput_per_slice") {
            can.ul_throughput = json(value.get<sa5_gen::XLThpt>());
        } else if (name == "tracking_areas") {
            can.tracking_areas = json(value.get<sa5_gen::TaiList_NrNrm>());
        } else if (name == "max_ues") {
            can.max_ues = value.get<std::int64_t>();
        } else if (name == "max_pdu_sessions") {
            can.max_pdu_sessions = value.get<std::int64_t>();
        } else {
            need(false, "capabilities: unknown \"" + name + "\"");
        }
    }
    return out;
}

json capability_attributes(const Capabilities& can) {
    json out = json::object();
    if (can.dl_latency_ms.has_value()) { // TS28541_SliceNrm.yaml: integers
        out["dLlatency"] = static_cast<std::int64_t>(std::ceil(*can.dl_latency_ms));
    }
    if (can.ul_latency_ms.has_value()) {
        out["uLlatency"] = static_cast<std::int64_t>(std::ceil(*can.ul_latency_ms));
    }
    for (const auto& [name, value] : {std::pair{"dLThptPerSliceSubnet", can.dl_throughput},
                                      std::pair{"uLThptPerSliceSubnet", can.ul_throughput},
                                      std::pair{"coverageAreaTAList", can.tracking_areas}}) {
        if (!value.is_null()) {
            out[name] = value;
        }
    }
    return out;
}

CoreSubnets::CoreSubnets(Settings settings, mns::Send send, nf_config::StateMap* state)
    : settings_(std::move(settings)), send_(std::move(send)), state_(state) {
    if (state_ != nullptr) {
        for (const auto& [function, text] : state_->load()) {
            const auto slices = json::parse(text, nullptr, false);
            if (slices.is_array()) {
                ours_[function] = slices.get<std::set<std::string>>();
            }
        }
    }
}

mns::Result<std::string> CoreSubnets::key_of(const json& profile) const {
    try {
        (void)profile.get<sa5_gen::SliceProfile>();
        for (const char* other : {"rANSliceSubnetProfile", "topSliceSubnetProfile"}) {
            if (profile.contains(other)) {
                return tl::make_unexpected(mns::invalid_value(
                    other, "this manager has slice subnets of the 5G core only"));
            }
        }
        if (!profile.contains("cNSliceSubnetProfile")) {
            return tl::make_unexpected(mns::missing_value("cNSliceSubnetProfile"));
        }
        const auto list = mns::snssais_of(
            profile.value("plmnInfoList", json::array()), settings_.plmn_id, "plmnInfoList");
        if (!list.has_value()) {
            return tl::make_unexpected(list.error());
        }
        const auto core = core_part(profile);
        const auto bad_number = [](const std::optional<std::int64_t>& n) {
            return n.has_value() && (*n < 0 || *n > 2147483647);
        };
        if (bad_number(ues_of(core)) || bad_number(sessions_of(core))) {
            return tl::make_unexpected(
                mns::invalid_value("cNSliceSubnetProfile", "a number that cannot be"));
        }
        std::string key;
        for (const auto& text : texts_in(profile)) {
            key += (key.empty() ? "" : ",") + text;
        }
        return key;
    } catch (const json::exception& e) {
        return tl::make_unexpected(mns::invalid_value("sliceProfile", e.what()));
    }
}

bool CoreSubnets::shared(const json& profile) const {
    return core_part(profile).value("resourceSharingLevel", "") == "SHARED";
}

std::optional<std::string> CoreSubnets::infeasible(const json& profile,
                                                   const std::vector<json>& others) const {
    static const std::set<std::string> kKnown{"maxNumberofUEs",
                                              "maxNumberOfPDUSessions",
                                              "dLLatency",
                                              "uLLatency",
                                              "dLThptPerSliceSubnet",
                                              "uLThptPerSliceSubnet",
                                              "coverageAreaTAList",
                                              "resourceSharingLevel"};
    const auto core = core_part(profile);
    const auto& can = settings_.capabilities;
    for (const auto& [name, unused] : core.items()) {
        if (!kKnown.contains(name)) {
            return name + " cannot be promised";
        }
    }
    for (const auto& [name, limit] :
         {std::pair{"dLLatency", can.dl_latency_ms}, std::pair{"uLLatency", can.ul_latency_ms}}) {
        if (core.contains(name) && (!limit.has_value() || core.at(name).get<double>() < *limit)) {
            return std::string(name) + " is below what this core reaches";
        }
    }
    for (const auto& [name, limit] : {std::pair{"dLThptPerSliceSubnet", can.dl_throughput},
                                      std::pair{"uLThptPerSliceSubnet", can.ul_throughput}}) {
        if (core.contains(name) && (number(core.at(name), "guaThpt") > number(limit, "guaThpt") ||
                                    number(core.at(name), "maxThpt") > number(limit, "maxThpt"))) {
            return std::string(name) + " is above what this core reaches";
        }
    }
    if (core.contains("coverageAreaTAList")) {
        for (const auto& tai : core.at("coverageAreaTAList")) {
            if (!can.tracking_areas.is_array() ||
                std::ranges::find(can.tracking_areas, tai) == can.tracking_areas.end()) {
                return "coverageAreaTAList has an area that this core does not serve";
            }
        }
    }
    // TS 28.541 isSubjectToNsac: admission control only comes with a number of UEs.
    if (sessions_of(core).has_value() && !ues_of(core).has_value()) {
        return "maxNumberOfPDUSessions needs maxNumberofUEs";
    }
    const auto mine = texts_in(profile);
    auto ues = ues_of(core);
    auto sessions = sessions_of(core);
    if ((can.max_ues.has_value() && !ues.has_value()) ||
        (can.max_pdu_sessions.has_value() && !sessions.has_value())) {
        return "this core has a limit, so the profile needs maxNumberofUEs and "
               "maxNumberOfPDUSessions";
    }
    for (const auto& other : others) {
        const auto theirs = texts_in(other);
        const bool same = mine == theirs;
        const bool meet =
            std::ranges::any_of(mine, [&](const auto& slice) { return theirs.contains(slice); });
        if (meet && (!same || !shared(profile) || !shared(other))) {
            return "another slice subnet has this S-NSSAI and is not shared";
        }
        ues = ues.value_or(0) + ues_of(core_part(other)).value_or(0);
        sessions = sessions.value_or(0) + sessions_of(core_part(other)).value_or(0);
    }
    if (can.max_ues.has_value() && *ues > *can.max_ues) {
        return "maxNumberofUEs: this core has no room for so many more";
    }
    if (can.max_pdu_sessions.has_value() && *sessions > *can.max_pdu_sessions) {
        return "maxNumberOfPDUSessions: this core has no room for so many more";
    }
    return std::nullopt;
}

CoreSubnets::Slices CoreSubnets::slices_of(const std::vector<mns::SliceInstance>& wanted) const {
    Slices out;
    for (const auto& instance : wanted) {
        // The profiles of a shared subnet add up; one without a limit takes the limit away.
        std::optional<std::int64_t> ues = 0;
        std::optional<std::int64_t> sessions = 0;
        for (const auto& profile : instance.profiles) {
            const auto add = [](std::optional<std::int64_t>& sum, std::optional<std::int64_t> n) {
                sum = sum.has_value() && n.has_value()
                          ? std::optional(std::min<std::int64_t>(*sum + *n, 2147483647))
                          : std::nullopt;
            };
            add(ues, ues_of(core_part(profile)));
            add(sessions, sessions_of(core_part(profile)));
        }
        for (const auto& text : texts_in(instance.profiles.front())) {
            json snssai{{"sst", std::stoi(text)}};
            if (const auto dash = text.find('-'); dash != std::string::npos) {
                snssai["sd"] = text.substr(dash + 1);
            }
            out[text] = {snssai, instance.dn, ues, sessions};
        }
    }
    return out;
}

json CoreSubnets::entry_for(const std::string& function_class, const Slice& slice) const {
    json plmn_info{{"plmnId", settings_.plmn_id}, {"snssai", slice.snssai}};
    if (function_class != kNsacf) {
        return plmn_info;
    }
    json entry{{"SnssaiInfo", {{"plmnInfo", plmn_info}, {"administrativeState", "UNLOCKED"}}},
               {"isSubjectToNsac", slice.max_ues.has_value()}};
    if (slice.max_ues.has_value()) {
        entry["maxNumberofUEs"] = *slice.max_ues;
        if (slice.max_pdu_sessions.has_value()) {
            entry["maxNumberofPDUSessions"] = *slice.max_pdu_sessions;
        }
    }
    return entry;
}

void CoreSubnets::remember(const std::string& function, std::set<std::string> slices) {
    if (ours_[function] == slices) {
        return;
    }
    if (state_ != nullptr) {
        state_->put(function, json(slices).dump());
    }
    ours_[function] = std::move(slices);
}

std::map<std::string, mns::Outcome>
CoreSubnets::apply(const std::vector<mns::SliceInstance>& wanted) {
    using State = mns::Outcome::State;
    std::map<std::string, mns::Outcome> out;
    json functions = json::array();
    for (const auto& function : settings_.functions) {
        functions.push_back(function.dn);
    }
    for (const auto& instance : wanted) {
        out[instance.dn].attributes = {{"managedFunctionRefList", functions},
                                       {"networkSliceSubnetType", "CN_SLICESUBNET"}};
    }
    const auto worse = [&](const std::string& instance, State state, const std::string& info) {
        auto& outcome = out[instance];
        if (outcome.state != State::Failed && outcome.state != state) {
            outcome.state = state;
            outcome.info = info;
        }
    };
    const auto all_slices = slices_of(wanted);

    // First what is there, so that a slice that cannot be had is put nowhere.
    std::map<std::string, json> lists;
    for (const auto& function : settings_.functions) {
        const auto attribute = attribute_of(mns::class_of(function.dn));
        const auto found = mns::ProvClient(function.mns_root, send_).get(function.dn);
        if (!found.has_value() || !found->value(attribute, json()).is_array()) {
            const auto why =
                function.dn + ": " +
                (found.has_value()           ? std::string("no ") + attribute
                 : found.error().status == 0 ? "no answer"
                                             : "HTTP " + std::to_string(found.error().status));
            spdlog::warn("nssms: {}", why);
            for (const auto& instance : wanted) {
                worse(instance.dn, State::Waiting, why);
            }
            continue;
        }
        const auto& list = lists[function.dn] = found->at(attribute);
        for (const auto& entry : list) {
            const auto text = slice_of_entry(mns::class_of(function.dn), entry);
            const auto slice = all_slices.find(text);
            if (slice != all_slices.end() && !ours_[function.dn].contains(text)) {
                worse(slice->second.instance,
                      State::Failed,
                      "S-NSSAI " + text + " is configured at " + function.dn + " already");
            }
        }
    }

    for (const auto& function : settings_.functions) {
        if (!lists.contains(function.dn)) {
            continue;
        }
        const auto object_class = mns::class_of(function.dn);
        const auto& now = lists.at(function.dn);
        json next = json::array();
        std::set<std::string> put;
        std::set<std::string> before;
        for (const auto& entry : now) {
            const auto text = slice_of_entry(object_class, entry);
            before.insert(text);
            const auto slice = all_slices.find(text);
            if (!ours_[function.dn].contains(text)) {
                next.push_back(entry); // not ours
            } else if (slice != all_slices.end() &&
                       out.at(slice->second.instance).state != State::Failed) {
                next.push_back(entry_for(object_class, slice->second));
                put.insert(text);
            }
        }
        for (const auto& [text, slice] : all_slices) {
            if (!before.contains(text) && out.at(slice.instance).state != State::Failed) {
                next.push_back(entry_for(object_class, slice));
                put.insert(text);
            }
        }
        if (next == now) {
            remember(function.dn, put);
            continue;
        }
        // Noted before the change: after a crash in between, these slices are still known as ours.
        auto claimed = ours_[function.dn];
        claimed.insert(put.begin(), put.end());
        remember(function.dn, claimed);
        const auto done = mns::ProvClient(function.mns_root, send_)
                              .patch(function.dn, {{attribute_of(object_class), next}});
        if (done.has_value()) {
            spdlog::info("nssms: {} has {} slice(s) of this manager now", function.dn, put.size());
            remember(function.dn, put);
            continue;
        }
        const auto refused = done.error().status >= 400 && done.error().status < 500;
        const auto why = function.dn + ": " +
                         (done.error().status == 0 ? "no answer"
                                                   : "HTTP " + std::to_string(done.error().status) +
                                                         " " + done.error().title);
        spdlog::warn("nssms: {}", why);
        for (const auto& [text, slice] : all_slices) {
            worse(slice.instance,
                  refused && !before.contains(text) ? State::Failed : State::Waiting,
                  why);
        }
    }
    return out;
}

} // namespace nssms
