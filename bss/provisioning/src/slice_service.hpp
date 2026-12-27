#pragma once

// A network slice as a TMF640 Service (ADR-0936): the role commonly called CSMF. A Service whose
// serviceSpecification.id is the configured one has the attributes of a ServiceProfile
// (TS28541_SliceNrm.yaml) as its serviceCharacteristic, each under its own name. It is realised by
// a NetworkSliceController at the network slice manager, with the Service's id
// (docs/PROVISIONING_MAPPING.md, Part A, slice rows):
//
//   state feasibilityChecked  a FeasibilityCheckAndReservationJob says FEASIBLE, else 409
//   state designed            stored only
//   state active              the slice is in the network
//   state inactive            its controller is LOCKED: the slice is out of the network
//   state reserved, terminated are refused
//   DELETE                    the controller goes, and the slice with it
//
// An answer comes when the network has done it, or has not within `activation_seconds`; then
// nothing is stored.

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <optional>
#include <string>

#include "mns_core/prov_mns.hpp"
#include "tmf640_service.hpp"

namespace provisioning::tmf640 {

struct SliceSettings {
    std::string specification_id;
    std::string manager_root; // {MnSRoot} of the network slice manager
    std::string base_dn;      // its base_dn
    std::chrono::milliseconds activation{10000};
};
// The setting `network_slices`; nullopt without it. Throws std::invalid_argument.
std::optional<SliceSettings> parse_slice_settings(const nlohmann::json& config);

// The ServiceProfile of a Service.
tl::expected<nlohmann::json, ServiceError> service_profile_of(const nlohmann::json& service);

class SliceServices {
public:
    SliceServices(SliceSettings settings, mns::Send send)
        : settings_(std::move(settings)), manager_(settings_.manager_root, std::move(send)) {}

    // Whether a request body or a stored Service is of a slice.
    bool is_slice(const nlohmann::json& service) const;

    tl::expected<nlohmann::json, ServiceError> create(ServiceStore& store, const std::string& body);
    tl::expected<nlohmann::json, ServiceError> patch(ServiceStore& store,
                                                     const std::string& id,
                                                     const std::string& body,
                                                     std::string* previous_state);
    tl::expected<nlohmann::json, ServiceError> remove(ServiceStore& store, const std::string& id);

private:
    std::string controller(const std::string& id) const;
    tl::expected<void, ServiceError> check_feasible(const nlohmann::json& profile) const;
    // Makes the slice of `service` be as its state says, and puts the slice into
    // `service.supportingResource`.
    tl::expected<void, ServiceError> realise(nlohmann::json& service) const;
    tl::expected<void, ServiceError> release(const std::string& id) const;

    const SliceSettings settings_;
    const mns::ProvClient manager_;
};

} // namespace provisioning::tmf640
