#include "slice_service.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <set>
#include <stdexcept>
#include <thread>
#include <utility>

#include "TMF640_ServiceActivation_v4_0_0.hpp"
#include "mns_core/names.hpp"

namespace provisioning::tmf640 {

using nlohmann::json;
using State = tmf_gen::ServiceStateType;

namespace {

tl::unexpected<ServiceError> bad(const std::string& detail) {
    return tl::unexpected(ServiceError{400, "Bad Request", detail});
}

// What the slice manager said, for the consumer.
tl::unexpected<ServiceError> refused(const mns::Problem& problem) {
    if (problem.status == 0 || problem.status >= 500 || problem.status == 403) {
        spdlog::warn("provisioning: slice manager: {} {}", problem.status, problem.title);
        return tl::unexpected(ServiceError{
            500, "Internal Server Error", "the slice manager did not do it; nothing was stored"});
    }
    if (problem.reason == "INFEASIBLE") {
        return tl::unexpected(
            ServiceError{409, "Conflict", "the network cannot do it: " + problem.title});
    }
    return bad("the slice manager refused it: " + problem.title);
}

bool live(const std::string& state) {
    return state == State::active || state == State::inactive;
}

// The checks that a new and a changed Service have in common.
tl::expected<void, ServiceError> check(const json& service) {
    static const std::set<std::string> kStates{
        State::feasibilityChecked, State::designed, State::active, State::inactive};
    if (service.value("category", "") != "RFS") {
        return bad("category must be \"RFS\" (ADR-0558 A7)");
    }
    const auto state = service.value("state", "");
    if (!kStates.contains(state)) {
        return bad("state of a network slice is feasibilityChecked, designed, active or inactive");
    }
    if (const auto profile = service_profile_of(service); !profile.has_value()) {
        return tl::unexpected(profile.error());
    }
    return {};
}

} // namespace

std::optional<SliceSettings> parse_slice_settings(const json& config) {
    if (!config.contains("network_slices")) {
        return std::nullopt;
    }
    const auto& given = config.at("network_slices");
    SliceSettings out;
    out.specification_id = given.value("service_specification_id", "");
    out.manager_root = given.value("mns_root", "");
    out.base_dn = given.value("base_dn", "");
    const auto seconds = given.value("activation_seconds", 10);
    if (out.specification_id.empty() || !out.manager_root.starts_with("https://") ||
        !mns::is_dn(out.base_dn) || seconds < 1 || seconds > 60) {
        throw std::invalid_argument(
            "network_slices needs service_specification_id, mns_root (https), base_dn (a DN) and "
            "activation_seconds of 1 to 60");
    }
    out.activation = std::chrono::seconds(seconds);
    return out;
}

tl::expected<json, ServiceError> service_profile_of(const json& service) {
    json profile = json::object();
    for (const auto& each : service.value("serviceCharacteristic", json::array())) {
        const auto name = each.value("name", "");
        if (name == "serviceProfileId") {
            return bad("serviceCharacteristic 'serviceProfileId' is not the consumer's");
        }
        if (profile.contains(name)) {
            return bad("serviceCharacteristic '" + name + "' appears more than once");
        }
        profile[name] = each.value("value", json());
    }
    if (!profile.contains("plmnInfoList")) {
        return bad("serviceCharacteristic 'plmnInfoList' is required: the S-NSSAI of the slice");
    }
    return profile;
}

bool SliceServices::is_slice(const json& service) const {
    return service.is_object() && service.value("serviceSpecification", json()).is_object() &&
           service.at("serviceSpecification").value("id", json()) ==
               json(settings_.specification_id);
}

std::string SliceServices::controller(const std::string& id) const {
    return mns::child_of(settings_.base_dn, "NetworkSliceController", id);
}

tl::expected<void, ServiceError> SliceServices::check_feasible(const json& profile) const {
    const auto job = mns::child_of(
        settings_.base_dn, "FeasibilityCheckAndReservationJob", sbi_core::generate_uuid_v4());
    const auto answer = manager_.put(job, {{"profile", profile}});
    if (!answer.has_value()) {
        return refused(answer.error());
    }
    if (const auto gone = manager_.remove(job); !gone.has_value()) {
        spdlog::warn("provisioning: {} stays at the slice manager: {}", job, gone.error().title);
    }
    if (answer->value("feasibilityResult", "") != "FEASIBLE") {
        return tl::unexpected(ServiceError{
            409, "Conflict", "the network cannot do it: " + answer->value("inFeasibleReason", "")});
    }
    return {};
}

tl::expected<void, ServiceError> SliceServices::realise(json& service) const {
    const auto state = service.at("state").get<std::string>();
    const auto profile = service_profile_of(service).value();
    if (state == State::feasibilityChecked) {
        return check_feasible(profile);
    }
    if (!live(state)) {
        return {};
    }
    const bool active = state == State::active;
    const auto dn = controller(service.at("id").get<std::string>());
    auto now = manager_.put(dn,
                            {{"inputServiceProfile", profile},
                             {"administrativeState", active ? "UNLOCKED" : "LOCKED"}});
    if (!now.has_value()) {
        return refused(now.error());
    }
    const auto end = std::chrono::steady_clock::now() + settings_.activation;
    while (true) {
        const auto monitor = now->value("processMonitor", json::object());
        const auto status = monitor.value("status", "");
        if (status == "FINSHED" && (!active || now->value("operationalState", "") == "ENABLED")) {
            break;
        }
        if (status == "FAILED") {
            return tl::unexpected(
                ServiceError{409,
                             "Conflict",
                             "the network cannot do it: " + monitor.value("resultStateInfo", "")});
        }
        if (std::chrono::steady_clock::now() >= end) {
            spdlog::warn("provisioning: {} is not ready in time: {}",
                         dn,
                         monitor.value("progressStateInfo", ""));
            return tl::unexpected(ServiceError{500,
                                               "Internal Server Error",
                                               "the network did not do it in time; nothing was "
                                               "stored"});
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (auto next = manager_.get(dn); next.has_value()) {
            now = std::move(next);
        } else if (next.error().status != 0) {
            return refused(next.error());
        }
    }
    const auto slice = now->value("networkSliceRef", "");
    service["supportingResource"] = json::array(
        {json{{"id", slice},
              {"href", settings_.manager_root + mns::kProvRoot + "/" + mns::path_of(slice)},
              {"name", "NetworkSlice"}}});
    return {};
}

tl::expected<void, ServiceError> SliceServices::release(const std::string& id) const {
    const auto gone = manager_.remove(controller(id));
    return gone.has_value() ? tl::expected<void, ServiceError>() : refused(gone.error());
}

tl::expected<json, ServiceError> SliceServices::create(ServiceStore& store,
                                                       const std::string& body) {
    json service;
    try {
        service = json(json::parse(body).get<tmf_gen::Service_Create>());
    } catch (const json::exception& e) {
        return bad(std::string("not a valid Service_Create: ") + e.what());
    }
    if (const auto good = check(service); !good.has_value()) {
        return tl::unexpected(good.error());
    }
    service["id"] = sbi_core::generate_uuid_v4();
    service["href"] = std::string(kApiRoot) + "/service/" + service["id"].get<std::string>();
    const auto id = service.at("id").get<std::string>();
    auto done = realise(service);
    if (done.has_value()) {
        try {
            // Normalised through the generated DTO, the shape that GET returns.
            service = json(service.get<tmf_gen::Service>());
            store.insert(service);
            return service;
        } catch (const std::exception& e) {
            spdlog::error("provisioning: Service {} of a slice is not stored: {}", id, e.what());
            done = tl::unexpected(
                ServiceError{500, "Internal Server Error", "the database refused it"});
        }
    }
    if (live(service.at("state").get<std::string>())) {
        if (const auto gone = release(id); !gone.has_value()) {
            spdlog::error("provisioning: {} stays at the slice manager", controller(id));
        }
    }
    return tl::unexpected(done.error());
}

tl::expected<json, ServiceError> SliceServices::patch(ServiceStore& store,
                                                      const std::string& id,
                                                      const std::string& body,
                                                      std::string* previous_state) {
    const auto patch = json::parse(body, nullptr, false);
    if (!patch.is_object()) {
        return bad("request body must be a Service_Update object");
    }
    for (const char* fixed : {"id", "href", "serviceSpecification", "supportingResource"}) {
        if (patch.contains(fixed)) {
            return bad(std::string(fixed) + " cannot be changed");
        }
    }
    return store.patch(id, [&](const json& stored) -> tl::expected<json, ServiceError> {
        const auto before = stored.at("state").get<std::string>();
        *previous_state = before;
        json next = stored;
        next.merge_patch(patch); // RFC 7396
        try {
            next = json(next.get<tmf_gen::Service>());
        } catch (const json::exception& e) {
            return bad(std::string("the patched object is not a valid Service: ") + e.what());
        }
        if (const auto good = check(next); !good.has_value()) {
            return tl::unexpected(good.error());
        }
        const auto after = next.at("state").get<std::string>();
        if (live(before) && !live(after)) {
            return bad("the slice of this Service exists: its state is active or inactive");
        }
        const bool same_slice = before == after && service_profile_of(stored).value() ==
                                                       service_profile_of(next).value();
        if (same_slice) {
            return next;
        }
        if (auto done = realise(next); !done.has_value()) {
            // As it was.
            if (live(before)) {
                auto old = stored;
                if (const auto back = realise(old); !back.has_value()) {
                    spdlog::error("provisioning: the slice of Service {} is not as before: {}",
                                  id,
                                  back.error().detail);
                }
            } else if (live(after)) {
                (void)release(id);
            }
            return tl::unexpected(done.error());
        }
        return next;
    });
}

tl::expected<json, ServiceError> SliceServices::remove(ServiceStore& store, const std::string& id) {
    return store.remove(id, [&](const json&) { return release(id); });
}

} // namespace provisioning::tmf640
