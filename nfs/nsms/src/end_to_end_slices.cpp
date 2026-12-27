#include "end_to_end_slices.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "TS28541_SliceNrm.hpp"
#include "mns_core/managed_function.hpp"
#include "mns_core/names.hpp"

namespace nsms {

using nlohmann::json;
using State = mns::Outcome::State;

namespace {

// Whether a controller at the subnet manager has this SliceProfile.
bool is_as_wanted(const json& controller, const json& slice_profile) {
    auto now = controller.value("inputSliceProfile", json::object());
    now.erase("sliceProfileId");
    return now == slice_profile;
}

} // namespace

Settings parse_settings(const json& config) {
    const auto need = [](bool good, const std::string& what) {
        if (!good) {
            throw std::invalid_argument(what);
        }
    };
    const auto subnetwork = [&](const std::string& dn, const std::string& name) {
        need(mns::is_dn(dn) && mns::class_of(dn) == "SubNetwork",
             name + " has to be the DN of a SubNetwork");
        return dn;
    };
    Settings out;
    out.base_dn = subnetwork(config.value("base_dn", ""), "base_dn");
    out.plmn_id = config.value("plmn_id", json::object());
    need(out.plmn_id.contains("mcc") && out.plmn_id.contains("mnc"), "plmn_id needs mcc and mnc");
    const auto manager = config.value("core_subnet_manager", json::object());
    out.subnet_manager = manager.value("mns_root", "");
    need(out.subnet_manager.starts_with("https://"),
         "core_subnet_manager.mns_root has to be an https address");
    out.subnet_base_dn = subnetwork(manager.value("base_dn", ""), "core_subnet_manager.base_dn");
    const auto others = config.value("radio_and_transport", json::object());
    for (const auto& [name, value] : others.items()) {
        need(name == "dl_latency_ms" || name == "ul_latency_ms",
             "radio_and_transport: unknown \"" + name + "\"");
        need(value.get<double>() >= 0, "radio_and_transport: " + name + " is below 0");
        (name == "dl_latency_ms" ? out.other_dl_latency_ms : out.other_ul_latency_ms) =
            value.get<double>();
    }
    return out;
}

tl::expected<json, std::string> slice_profile_of(const Settings& settings,
                                                 const json& service_profile) {
    json core = json::object();
    for (const auto& [name, value] : service_profile.items()) {
        if (name == "plmnInfoList" || name == "serviceProfileId" || name == "sst") {
            continue;
        }
        if (name == "maxNumberofUEs") {
            core[name] = value;
            core[name].erase("servAttrCom");
        } else if (name == "maxNumberofPDUSessions") {
            if (value.contains("nOofPDUSessions")) {
                core["maxNumberOfPDUSessions"] = value.at("nOofPDUSessions");
            }
        } else if (name == "networkSliceSharingIndicator") {
            core["resourceSharingLevel"] = value;
        } else if (name == "dLThptPerSlice" || name == "uLThptPerSlice") {
            core[name + "Subnet"] = value;
            core[name + "Subnet"].erase("servAttrCom");
        } else if (name == "dLLatency" || name == "uLLatency") {
            const auto& others =
                name == "dLLatency" ? settings.other_dl_latency_ms : settings.other_ul_latency_ms;
            if (!others.has_value()) {
                return tl::make_unexpected(
                    name + ": what the radio and the transport network need of it is not known");
            }
            const auto left = value.get<double>() - *others;
            if (left <= 0) {
                return tl::make_unexpected(name + " is below what the radio and the transport "
                                                  "network need");
            }
            core[name] = left;
        } else {
            return tl::make_unexpected(name + " cannot be promised");
        }
    }
    return json{{"plmnInfoList", service_profile.at("plmnInfoList")},
                {"cNSliceSubnetProfile", core}};
}

EndToEndSlices::EndToEndSlices(Settings settings, mns::Send send, nf_config::StateMap* state)
    : settings_(std::move(settings)), subnets_(settings_.subnet_manager, std::move(send)),
      state_(state) {
    if (state_ != nullptr) {
        for (const auto& [id, unused] : state_->load()) {
            placed_.insert(id);
        }
    }
}

std::string EndToEndSlices::controller(const std::string& profile_id) const {
    return mns::child_of(settings_.subnet_base_dn, "NetworkSliceSubnetController", profile_id);
}

mns::Result<std::string> EndToEndSlices::key_of(const json& profile) const {
    try {
        (void)profile.get<sa5_gen::ServiceProfile>();
        const auto list = profile.value("plmnInfoList", json::array());
        const auto slices = mns::snssais_of(list, settings_.plmn_id, "plmnInfoList");
        if (!slices.has_value()) {
            return tl::make_unexpected(slices.error());
        }
        if (profile.contains("sst") && std::ranges::any_of(*slices, [&](const json& snssai) {
                return snssai.at("sst") != profile.at("sst");
            })) {
            return tl::make_unexpected(
                mns::invalid_value("sst", "plmnInfoList has a slice of another type"));
        }
        (void)slice_profile_of(settings_, profile); // throws for a value of a wrong type
        std::string key;
        for (const auto& text : mns::texts_of(list)) {
            key += (key.empty() ? "" : ",") + text;
        }
        return key;
    } catch (const json::exception& e) {
        return tl::make_unexpected(mns::invalid_value("serviceProfile", e.what()));
    }
}

bool EndToEndSlices::shared(const json& profile) const {
    return profile.value("networkSliceSharingIndicator", "") == "SHARED";
}

std::optional<std::string> EndToEndSlices::infeasible(const json& profile,
                                                      const std::vector<json>& others) const {
    const auto wanted = slice_profile_of(settings_, profile);
    if (!wanted.has_value()) {
        return wanted.error();
    }
    // Those that the subnet manager may not have yet.
    const auto mine = mns::texts_of(profile.at("plmnInfoList"));
    for (const auto& other : others) {
        const auto theirs = mns::texts_of(other.at("plmnInfoList"));
        const bool meet =
            std::ranges::any_of(mine, [&](const auto& slice) { return theirs.contains(slice); });
        if (meet && (mine != theirs || !shared(profile) || !shared(other))) {
            return "another network slice has this S-NSSAI and is not shared";
        }
    }
    const auto text = [](const mns::Problem& problem) {
        return problem.status == 0 ? "the manager of the core's slice subnets does not answer"
                                   : "the manager of the core's slice subnets: " + problem.title;
    };
    // A change of one that it has: a feasibility job would count that one twice, so the change is
    // made there now. If it is refused, all stays as it was.
    if (const auto id = profile.value("serviceProfileId", ""); mns::is_id(id)) {
        if (const auto found = subnets_.get(controller(id)); found.has_value()) {
            if (is_as_wanted(*found, *wanted)) {
                return std::nullopt;
            }
            const auto changed = subnets_.patch(controller(id), {{"inputSliceProfile", *wanted}});
            return changed.has_value() ? std::nullopt : std::optional(text(changed.error()));
        }
    }
    const auto job = mns::child_of(settings_.subnet_base_dn,
                                   "FeasibilityCheckAndReservationJob",
                                   sbi_core::generate_uuid_v4());
    const auto answer = subnets_.put(job, {{"profile", *wanted}});
    if (!answer.has_value()) {
        return text(answer.error());
    }
    if (const auto gone = subnets_.remove(job); !gone.has_value()) {
        spdlog::warn("nsms: {} stays at the subnet manager: {}", job, gone.error().title);
    }
    if (answer->value("feasibilityResult", "") == "FEASIBLE") {
        return std::nullopt;
    }
    return answer->value("inFeasibleReason", "the core cannot have such a slice subnet");
}

// One ServiceProfile at the subnet manager, as a controller with the same ID.
mns::Outcome EndToEndSlices::place(const std::string& id, const json& service_profile) {
    const auto dn = controller(id);
    const auto wanted = slice_profile_of(settings_, service_profile);
    if (!wanted.has_value()) {
        return {.state = State::Failed, .info = wanted.error()};
    }
    if (!placed_.contains(id)) { // noted first: after a crash it is still known as ours
        if (state_ != nullptr) {
            state_->put(id, "{}");
        }
        placed_.insert(id);
    }
    auto found = subnets_.get(dn);
    if (!found.has_value() && found.error().status == 404) {
        found = subnets_.put(dn, {{"inputSliceProfile", *wanted}});
        if (!found.has_value() && found.error().status != 0) {
            return {.state = State::Failed, .info = "slice subnet refused: " + found.error().title};
        }
    } else if (found.has_value()) {
        if (!is_as_wanted(*found, *wanted)) {
            const auto changed = subnets_.patch(dn, {{"inputSliceProfile", *wanted}});
            if (!changed.has_value()) {
                return {.state = State::Waiting,
                        .info = "change of the slice subnet refused: " + changed.error().title};
            }
            return {.state = State::Waiting, .info = "the slice subnet changes"};
        }
    }
    if (!found.has_value()) {
        return {.state = State::Waiting,
                .info = found.error().status == 0 ? "no answer from the subnet manager"
                                                  : "subnet manager: " + found.error().title};
    }
    mns::Outcome out;
    const auto monitor = found->value("processMonitor", json::object());
    const auto status = monitor.value("status", "");
    if (status == "FAILED") {
        out = {.state = State::Failed,
               .info = "slice subnet: " + monitor.value("resultStateInfo", "")};
    } else if (status != "FINSHED" || found->value("operationalState", "") != "ENABLED") {
        out = {.state = State::Waiting,
               .info = "slice subnet: " + monitor.value("progressStateInfo", "not ready yet")};
    }
    if (found->contains("networkSliceSubnetRef")) {
        out.attributes = {{"networkSliceSubnetRef", found->at("networkSliceSubnetRef")}};
    }
    return out;
}

std::map<std::string, mns::Outcome>
EndToEndSlices::apply(const std::vector<mns::SliceInstance>& wanted) {
    std::set<std::string> ids;
    for (const auto& instance : wanted) {
        for (const auto& profile : instance.profiles) {
            ids.insert(profile.at("serviceProfileId").get<std::string>());
        }
    }
    // First what ends: a new slice may need its room.
    const auto before = placed_;
    for (const auto& id : before) {
        if (ids.contains(id)) {
            continue;
        }
        if (const auto gone = subnets_.remove(controller(id)); !gone.has_value()) {
            spdlog::warn("nsms: {} is still at the subnet manager: {}", id, gone.error().title);
            continue; // again next time
        }
        if (state_ != nullptr) {
            state_->remove(id);
        }
        placed_.erase(id);
        spdlog::info("nsms: slice subnet of ServiceProfile {} given back", id);
    }

    std::map<std::string, mns::Outcome> out;
    for (const auto& instance : wanted) {
        auto& all = out[instance.dn];
        std::size_t failed = 0;
        for (const auto& profile : instance.profiles) {
            const auto one = place(profile.at("serviceProfileId").get<std::string>(), profile);
            failed += one.state == State::Failed;
            if (one.state != State::Done && all.state == State::Done) {
                all.state = State::Waiting;
                all.info = one.info;
            }
            all.attributes.update(one.attributes);
        }
        // One of several that share a slice does not end the others.
        if (failed == instance.profiles.size()) {
            all.state = State::Failed;
        }
    }
    return out;
}

} // namespace nsms
