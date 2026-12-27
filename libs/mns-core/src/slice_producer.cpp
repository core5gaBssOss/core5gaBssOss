#include "mns_core/slice_producer.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "mns_core/names.hpp"

namespace mns {

using nlohmann::json;
using Clock = std::chrono::system_clock;

namespace {

constexpr const char* kJob = "FeasibilityCheckAndReservationJob";

std::string now_text() {
    return sbi_core::format_rfc3339(Clock::now());
}

// "FINSHED" is how TS28623_GenericNrm.yaml writes it.
json monitor(const char* status,
             int percent,
             const std::string& progress,
             const std::string& result) {
    json out{{"status", status}, {"progressPercentage", percent}};
    if (!progress.empty()) {
        out["progressStateInfo"] = progress;
    }
    if (!result.empty()) {
        out["resultStateInfo"] = result;
    }
    return out;
}

bool running(const json& controller) {
    return controller.at("processMonitor").at("status") == json("RUNNING");
}
bool failed(const json& controller) {
    return controller.at("processMonitor").at("status") == json("FAILED");
}
bool locked(const json& object) {
    return object.value("administrativeState", "") == "LOCKED";
}

Problem infeasible_problem(const std::string& why) {
    return {.type = "APPLICATION_LAYER_ERROR", .reason = "INFEASIBLE", .title = why};
}

Result<std::string> admin_state(const json& attributes) {
    const auto state = attributes.value("administrativeState", json("UNLOCKED"));
    if (state != json("LOCKED") && state != json("UNLOCKED")) {
        return tl::make_unexpected(
            invalid_value("administrativeState", "it is LOCKED or UNLOCKED"));
    }
    return state.get<std::string>();
}

} // namespace

const SliceNames& subnet_names() {
    static const SliceNames names{.instance = "NetworkSliceSubnet",
                                  .controller = "NetworkSliceSubnetController",
                                  .input = "inputSliceProfile",
                                  .profile_id = "sliceProfileId",
                                  .instance_ref = "networkSliceSubnetRef",
                                  .profiles = "sliceProfileList",
                                  .controllers_ref = "networkSliceSubnetControllerRef"};
    return names;
}

const SliceNames& slice_names() {
    static const SliceNames names{.instance = "NetworkSlice",
                                  .controller = "NetworkSliceController",
                                  .input = "inputServiceProfile",
                                  .profile_id = "serviceProfileId",
                                  .instance_ref = "networkSliceRef",
                                  .profiles = "serviceProfileList",
                                  .controllers_ref = "networkSliceControllerRef"};
    return names;
}

SliceProducer::SliceProducer(const SliceNames& names,
                             ObjectStore& store,
                             Realizer& realizer,
                             Settings settings,
                             std::set<std::string> read_only_classes)
    : names_(names), store_(store), realizer_(realizer), settings_(settings),
      read_only_(std::move(read_only_classes)),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}

std::optional<json> SliceProducer::attributes(const std::string& dn) {
    return seen_now(dn);
}

std::optional<json> SliceProducer::seen_now(const std::string& dn) const {
    auto found = store_.get(dn);
    // A reservation ends by itself.
    if (found.has_value() && class_of(dn) == kJob &&
        found->value("resourceReservationStatus", "") == "RESERVED") {
        const auto end = sbi_core::parse_rfc3339(
            found->at("reservationExpiration").value("endTime", std::string()));
        if (!end.has_value() || *end <= Clock::now()) {
            (*found)["resourceReservationStatus"] = "UNRESERVED";
        }
    }
    return found;
}

std::optional<std::set<std::string>> SliceProducer::writable(const std::string& object_class) {
    using Names = std::set<std::string>;
    if (object_class == names_.controller) {
        return Names{names_.input, "administrativeState"};
    }
    if (object_class == names_.instance) {
        return Names{"administrativeState"};
    }
    if (object_class == kJob) {
        return Names{"profile", "resourceReservation", "requestedReservationExpiration"};
    }
    if (object_class == kSubscriptionClass) {
        return Names{"notificationRecipientAddress", "notificationTypes", "scope"};
    }
    if (object_class == class_of(store_.base()) || read_only_.contains(object_class)) {
        return Names{};
    }
    return std::nullopt;
}

// The profiles that have a claim: of the controllers, and those that are reserved for later.
std::vector<json> SliceProducer::taken(const std::string& except_id) const {
    std::vector<json> out;
    for (const auto& dn : store_.of_class(names_.controller)) {
        const auto controller = store_.get(dn).value();
        if (!failed(controller) && controller.at(names_.profile_id) != json(except_id)) {
            out.push_back(controller.at(names_.input));
        }
    }
    for (const auto& dn : store_.of_class(kJob)) {
        const auto job = seen_now(dn).value();
        if (job.value("resourceReservationStatus", "") == "RESERVED" &&
            job.at("profile").at(names_.profile_id) != json(except_id)) {
            out.push_back(job.at("profile"));
        }
    }
    return out;
}

std::string SliceProducer::instance_of(const std::string& key) const {
    for (const auto& dn : store_.of_class(names_.instance)) {
        const json profiles = store_.get(dn).value().at(names_.profiles);
        if (!profiles.empty() && realizer_.key_of(profiles.front()).value_or("") == key) {
            return dn;
        }
    }
    return "";
}

// The slice's list of profiles follows its controllers; without any, the slice ends.
void SliceProducer::renew_instance(const std::string& dn) {
    auto instance = store_.get(dn).value_or(
        json{{"administrativeState", "UNLOCKED"}, {"operationalState", "DISABLED"}});
    json profiles = json::array();
    json controllers = json::array();
    for (const auto& each : store_.of_class(names_.controller)) {
        const auto controller = store_.get(each).value();
        if (controller.value(names_.instance_ref, "") == dn && !failed(controller)) {
            profiles.push_back(controller.at(names_.input));
            controllers.push_back(each);
        }
    }
    if (profiles.empty()) {
        store_.erase(dn);
        return;
    }
    instance[names_.profiles] = profiles;
    instance[names_.controllers_ref] = controllers;
    store_.put(dn, instance);
}

// The attributes of a controller for `profile`, which has its ID afterwards. Has mutex_.
Result<json> SliceProducer::new_controller(const json& profile, const std::string& state) {
    if (!profile.is_object()) {
        return tl::make_unexpected(missing_value(names_.input));
    }
    const auto key = realizer_.key_of(profile);
    if (!key.has_value()) {
        return tl::make_unexpected(key.error());
    }
    // The ID of a feasibility job, whose reservation this allocation uses; any other is not taken.
    std::string job;
    auto id = sbi_core::generate_uuid_v4();
    for (const auto& dn : store_.of_class(kJob)) {
        const auto found = store_.get(dn).value();
        if (profile.contains(names_.profile_id) &&
            found.at("profile").at(names_.profile_id) == profile.at(names_.profile_id) &&
            found.value("resourceReservationStatus", "") != "USED") {
            job = dn;
            id = found.at("profile").at(names_.profile_id).get<std::string>();
        }
    }
    const auto others = taken(id);
    if (const auto why = realizer_.infeasible(profile, others); why.has_value()) {
        return tl::make_unexpected(infeasible_problem(*why));
    }
    auto instance = instance_of(*key);
    if (instance.empty()) {
        instance = child_of(store_.base(), names_.instance, sbi_core::generate_uuid_v4());
    }
    if (!job.empty()) {
        auto done = store_.get(job).value();
        if (done.contains("resourceReservationStatus")) {
            done["resourceReservationStatus"] = "USED";
            store_.put(job, done);
        }
    }
    auto input = profile;
    input[names_.profile_id] = id;
    auto progress = monitor("RUNNING", 0, "accepted", "");
    progress["startTime"] = now_text();
    return json{{names_.input, input},
                {names_.profile_id, id},
                {"operationalState", "DISABLED"},
                {"administrativeState", state},
                {"processMonitor", progress},
                {names_.instance_ref, instance}};
}

Result<json> SliceProducer::judged_job(const std::string& dn, const json& attributes) const {
    static const std::set<std::string> kInputs{
        "profile", "resourceReservation", "requestedReservationExpiration"};
    for (const auto& name : {"recommendationRequest", "feasibilityTimeWindow"}) {
        if (attributes.contains(name)) {
            return tl::make_unexpected(
                Problem{.reason = "NEW_ATTRIBUTE_NAME_INVALID",
                        .title = std::string(name) + " is not supported",
                        .bad_attributes = {std::string("#/attributes/") + name}});
        }
    }
    auto job = json::object();
    for (const auto& name : kInputs) {
        if (attributes.contains(name)) {
            job[name] = attributes.at(name);
        }
    }
    if (!job.value("profile", json()).is_object()) {
        return tl::make_unexpected(missing_value("profile"));
    }
    const auto reserve = job.value("resourceReservation", json(false));
    if (!reserve.is_boolean() || (reserve == json(true) && !settings_.reservations)) {
        return tl::make_unexpected(invalid_value(
            "resourceReservation",
            settings_.reservations ? "it is true or false" : "nothing can be reserved here"));
    }
    const auto key = realizer_.key_of(job.at("profile"));
    if (!key.has_value()) {
        auto problem = key.error();
        problem.bad_attributes = {"#/attributes/profile"};
        return tl::make_unexpected(std::move(problem));
    }
    const auto latest = Clock::now() + settings_.longest_reservation;
    auto until = latest;
    if (job.contains("requestedReservationExpiration")) {
        const auto& window = job.at("requestedReservationExpiration");
        const auto end = window.is_object() && window.value("endTime", json()).is_string()
                             ? sbi_core::parse_rfc3339(window.at("endTime").get<std::string>())
                             : std::nullopt;
        if (!end.has_value() || *end <= Clock::now()) {
            return tl::make_unexpected(invalid_value("requestedReservationExpiration",
                                                     "endTime has to be a time to come"));
        }
        until = std::min(latest, *end);
    }
    const auto before = store_.get(dn);
    const auto id = before.has_value()
                        ? before->at("profile").at(names_.profile_id).get<std::string>()
                        : sbi_core::generate_uuid_v4();
    job["profile"][names_.profile_id] = id;
    job["processMonitor"] = monitor("FINSHED", 100, "", "");
    job["processMonitor"]["endTime"] = now_text();

    const auto others = taken(id);
    const auto why = realizer_.infeasible(job.at("profile"), others);
    job["feasibilityResult"] = why.has_value() ? "INFEASIBLE" : "FEASIBLE";
    if (why.has_value()) {
        job["inFeasibleReason"] = *why;
    }
    if (job.value("resourceReservation", false)) {
        job["resourceReservationStatus"] = why.has_value() ? "UNRESERVED" : "RESERVED";
        if (why.has_value()) {
            job["reservationFailureReason"] = *why;
        } else {
            job["reservationExpiration"] = {{"startTime", now_text()},
                                            {"endTime", sbi_core::format_rfc3339(until)}};
        }
    }
    return job;
}

Result<std::string> SliceProducer::create(const std::string& parent,
                                          const std::string& object_class,
                                          const std::optional<std::string>& id,
                                          const json& attributes) {
    const std::lock_guard lock(mutex_);
    if (!store_.get(parent).has_value()) {
        return tl::make_unexpected(Problem{.status = 422,
                                           .type = "REQUEST_OBJECTS_MISMATCH",
                                           .reason = "NEW_OBJECTS_PARENT_NOT_FOUND",
                                           .title = "no " + parent});
    }
    if (object_class != names_.controller && object_class != kJob &&
        object_class != kSubscriptionClass) {
        return tl::make_unexpected(
            not_allowed("OBJECT_CREATION_NOT_ALLOWED", "a consumer creates no " + object_class));
    }
    if (parent != store_.base()) {
        return tl::make_unexpected(
            Problem{.reason = "NEW_OBJECT_CONTAINMENT_INVALID",
                    .title = object_class + " belongs below " + store_.base()});
    }
    if (store_.of_class(object_class).size() >= settings_.max_objects) {
        return tl::make_unexpected(Problem{.status = 500,
                                           .type = "SERVER_LIMITATION",
                                           .reason = "",
                                           .title = "too many objects of " + object_class});
    }
    const auto dn =
        child_of(parent, object_class, id.has_value() ? *id : sbi_core::generate_uuid_v4());
    if (object_class == kSubscriptionClass) {
        if (const auto good = ObjectStore::check_subscription(attributes); !good.has_value()) {
            return tl::make_unexpected(good.error());
        }
        store_.put(dn, attributes);
        return dn;
    }
    if (object_class == kJob) {
        const auto job = judged_job(dn, attributes);
        if (!job.has_value()) {
            return tl::make_unexpected(job.error());
        }
        store_.put(dn, *job);
        return dn;
    }
    const auto state = admin_state(attributes);
    if (!state.has_value()) {
        return tl::make_unexpected(state.error());
    }
    const auto controller = new_controller(attributes.value(names_.input, json()), *state);
    if (!controller.has_value()) {
        return tl::make_unexpected(controller.error());
    }
    store_.put(dn, *controller);
    renew_instance(controller->at(names_.instance_ref).get<std::string>());
    wake();
    return dn;
}

Result<void> SliceProducer::change(const std::string& dn, const json& attributes) {
    const std::lock_guard lock(mutex_);
    const auto before = store_.get(dn);
    if (!before.has_value()) {
        return tl::make_unexpected(Problem{
            .status = 404, .type = "IE_NOT_FOUND", .reason = "OBJECT_NOT_FOUND", .title = dn});
    }
    const auto object_class = class_of(dn);
    if (object_class == kSubscriptionClass) {
        if (const auto good = ObjectStore::check_subscription(attributes); !good.has_value()) {
            return good;
        }
        store_.put(dn, attributes);
        return {};
    }
    if (object_class == kJob) {
        if (before->value("resourceReservationStatus", "") == "USED") {
            return tl::make_unexpected(
                not_allowed("ATTRIBUTE_NOT_WRITABLE", "its reservation was used"));
        }
        const auto job = judged_job(dn, attributes);
        if (!job.has_value()) {
            return tl::make_unexpected(job.error());
        }
        store_.put(dn, *job);
        return {};
    }
    const auto state = admin_state(attributes);
    if (!state.has_value()) {
        return tl::make_unexpected(state.error());
    }
    auto after = *before;
    after["administrativeState"] = *state;
    if (object_class == names_.controller) {
        auto profile = attributes.value(names_.input, json());
        if (!profile.is_object()) {
            return tl::make_unexpected(missing_value(names_.input));
        }
        const auto id = before->at(names_.profile_id).get<std::string>();
        profile[names_.profile_id] = id; // not the consumer's
        const auto key = realizer_.key_of(profile);
        if (!key.has_value()) {
            return tl::make_unexpected(key.error());
        }
        if (failed(*before)) {
            return tl::make_unexpected(not_allowed(
                "ATTRIBUTE_NOT_WRITABLE", "its allocation failed; delete it and ask again"));
        }
        if (key != realizer_.key_of(before->at(names_.input))) {
            return tl::make_unexpected(
                not_allowed("ATTRIBUTE_INVARIANT", "another S-NSSAI is another slice"));
        }
        if (const auto why = realizer_.infeasible(profile, taken(id)); why.has_value()) {
            return tl::make_unexpected(infeasible_problem(*why));
        }
        after[names_.input] = profile;
        if (after != *before) {
            after["processMonitor"] = monitor("RUNNING", 0, "change accepted", "");
            after["processMonitor"]["startTime"] = now_text();
        }
    }
    store_.put(dn, after);
    renew_instance(
        object_class == names_.controller ? after.at(names_.instance_ref).get<std::string>() : dn);
    wake();
    return {};
}

Result<void> SliceProducer::remove(const std::string& dn) {
    const std::lock_guard lock(mutex_);
    const auto object_class = class_of(dn);
    if (object_class == names_.instance || object_class == class_of(store_.base()) ||
        read_only_.contains(object_class)) {
        return tl::make_unexpected(
            not_allowed("OBJECT_DELETION_NOT_ALLOWED",
                        object_class == names_.instance
                            ? "a slice ends with the last " + names_.controller + " of it"
                            : "a consumer deletes no " + object_class));
    }
    const auto before = store_.get(dn);
    store_.erase(dn);
    if (before.has_value() && object_class == names_.controller) {
        const auto instance = before->at(names_.instance_ref).get<std::string>();
        if (store_.get(instance).has_value()) {
            renew_instance(instance);
        }
        wake();
    }
    return {};
}

Result<std::string> SliceProducer::allocate(const json& profile) {
    const auto dn =
        create(store_.base(), names_.controller, std::nullopt, {{names_.input, profile}});
    if (!dn.has_value()) {
        return dn;
    }
    const auto controller = store_.get(*dn);
    if (!controller.has_value()) {
        return tl::make_unexpected(Problem{.status = 409, .title = "deleted at the same time"});
    }
    return controller->at(names_.profile_id).get<std::string>();
}

Result<void> SliceProducer::deallocate(const std::string& profile_id,
                                       const std::string& instance_dn) {
    for (const auto& dn : store_.of_class(names_.controller)) {
        const auto controller = store_.get(dn);
        if (controller.has_value() && controller->at(names_.profile_id) == json(profile_id) &&
            controller->at(names_.instance_ref) == json(instance_dn)) {
            return remove(dn);
        }
    }
    return tl::make_unexpected(Problem{.status = 404,
                                       .type = "IE_NOT_FOUND",
                                       .reason = "OBJECT_NOT_FOUND",
                                       .title = "no such profile in this " + names_.instance});
}

// Has mutex_.
std::vector<SliceInstance> SliceProducer::wanted() const {
    std::vector<SliceInstance> out;
    for (const auto& dn : store_.of_class(names_.instance)) {
        const auto instance = store_.get(dn).value();
        SliceInstance one{.dn = dn, .key = "", .profiles = {}};
        for (const auto& each : instance.at(names_.controllers_ref)) {
            const auto controller = store_.get(each.get<std::string>());
            if (controller.has_value() && !locked(*controller) && !locked(instance)) {
                one.profiles.push_back(controller->at(names_.input));
            }
        }
        if (!one.profiles.empty()) {
            one.key = realizer_.key_of(one.profiles.front()).value_or("");
            out.push_back(std::move(one));
        }
    }
    return out;
}

// Has mutex_.
void SliceProducer::set_outcome(const std::string& instance, const Outcome& outcome) {
    const bool done = outcome.state == Outcome::State::Done;
    bool ends = false;
    for (const auto& dn : store_.of_class(names_.controller)) {
        auto controller = store_.get(dn).value();
        if (controller.at(names_.instance_ref) != json(instance) || failed(controller)) {
            continue;
        }
        const auto started = controller.at("processMonitor").value("startTime", now_text());
        const bool was_running = running(controller);
        controller["operationalState"] = done ? "ENABLED" : "DISABLED";
        controller.erase("availabilityStatus");
        if (done || locked(controller)) {
            if (was_running) {
                controller["processMonitor"] = monitor("FINSHED", 100, "", "");
                controller["processMonitor"]["startTime"] = started;
                controller["processMonitor"]["endTime"] = now_text();
            }
        } else if (outcome.state == Outcome::State::Failed && was_running) {
            controller["processMonitor"] = monitor("FAILED", 100, "", outcome.info);
            controller["processMonitor"]["startTime"] = started;
            controller["processMonitor"]["endTime"] = now_text();
            controller["availabilityStatus"] = "FAILED";
            ends = true;
            spdlog::warn("management: {} failed: {}", dn, outcome.info);
        } else {
            controller["availabilityStatus"] = "DEPENDENCY";
            controller["processMonitor"]["progressStateInfo"] = outcome.info;
        }
        store_.put(dn, controller);
    }
    if (ends) {
        renew_instance(instance);
        wake(); // what of it is in the network already has to go
    }
    if (auto object = store_.get(instance); object.has_value()) {
        object->update(outcome.attributes);
        (*object)["operationalState"] = done ? "ENABLED" : "DISABLED";
        store_.put(instance, *object);
    }
}

void SliceProducer::wake() {
    ++change_;
    changed_.notify_all();
}

void SliceProducer::run(const std::stop_token& stop) {
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
        const auto seen = change_;
        const auto instances = wanted();
        const auto all = store_.of_class(names_.instance);
        lock.unlock();
        std::map<std::string, Outcome> outcomes;
        try {
            outcomes = realizer_.apply(instances);
        } catch (const std::exception& e) {
            spdlog::error("management: {}", e.what());
            for (const auto& one : instances) {
                outcomes[one.dn] = {.state = Outcome::State::Waiting, .info = e.what()};
            }
        }
        lock.lock();
        if (change_ != seen) {
            continue; // these outcomes are of the state before the change
        }
        auto pause = settings_.again;
        for (const auto& [dn, outcome] : outcomes) {
            if (outcome.state == Outcome::State::Waiting) {
                pause = std::min(pause, settings_.soon);
            }
        }
        for (const auto& dn : all) {
            const auto it = outcomes.find(dn);
            // One without an outcome is locked: it is out of the network.
            set_outcome(dn,
                        it != outcomes.end()
                            ? it->second
                            : Outcome{.state = Outcome::State::Waiting, .info = "locked"});
        }
        changed_.wait_for(lock, stop, pause, [&] { return change_ != seen; });
    }
}

void add_profile_routes(sbi_core::http2::Server& server,
                        SliceProducer& producer,
                        const std::set<std::string>& managers,
                        const std::string& self_base,
                        const std::string& root,
                        const std::string& dn_query) {
    using sbi_core::http2::Request;
    using sbi_core::http2::Response;
    server.add_route(
        "POST",
        root,
        [&producer, managers, self_base, root](const Request& req) {
            if (!is_manager(req, managers)) {
                return no_manager_response(req);
            }
            const auto profile = json::parse(req.body, nullptr, false);
            if (!profile.is_object()) {
                return problem_response(
                    {.reason = "NEW_OBJECT_REPRESENTATION_INVALID", .title = "no JSON object"});
            }
            const auto id = producer.allocate(profile);
            if (!id.has_value()) {
                return problem_response(id.error());
            }
            auto resp = Response::json(201, json(*id).dump());
            resp.headers.emplace("location", self_base + root + "/" + *id);
            return resp;
        },
        sbi_core::http2::RouteAuth::None);
    server.add_route(
        "DELETE",
        root + "/{profileId}",
        [&producer, managers, dn_query](const Request& req) {
            if (!is_manager(req, managers)) {
                return no_manager_response(req);
            }
            const auto dn = req.query_params.find(dn_query);
            if (dn == req.query_params.end()) {
                return problem_response({.reason = "QUERY_PARAMS_MISSING", .title = dn_query});
            }
            const auto done = producer.deallocate(req.path_params.at("profileId"), dn->second);
            if (!done.has_value()) {
                return problem_response(done.error());
            }
            Response resp;
            resp.status = 204;
            return resp;
        },
        sbi_core::http2::RouteAuth::None);
}

} // namespace mns
