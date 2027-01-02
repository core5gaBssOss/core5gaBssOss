// The attribute nsacfInfoSnssai of this NSACF (TS28541_5GcNrm.yaml NsacfInfoSnssai): which slices
// it counts and how many UEs and PDU sessions each may have, as a slice manager sees and sets it
// (ADR-0935).
#pragma once

#include <nlohmann/json.hpp>

#include <map>
#include <mutex>
#include <string>

#include "mns_core/prov_mns.hpp"
#include "stores.hpp"

namespace nsacf {

// Of a slice whose UEs or PDU sessions are not limited: the highest value of a Uinteger that fits
// every consumer.
constexpr std::int64_t kNoLimit = 2147483647;

class ManagedSlices {
public:
    // With a primary NSACF the numbers come from there (ADR-0914): here a new slice starts at 0.
    ManagedSlices(SliceAdmissionStore& store, nlohmann::json plmn_id, bool has_primary);

    nlohmann::json list();
    // All of them. A slice that stays keeps what was admitted to it; a missing one is not known
    // here any more.
    mns::Result<void> set(const nlohmann::json& list);
    // The setting `slices`, in the same way (ADR-1087). Else why it cannot be.
    tl::expected<void, std::string> set_configured(const nlohmann::json& slices);

private:
    SliceAdmissionStore& store_;
    const nlohmann::json plmn_id_;
    const bool has_primary_;
    std::mutex mutex_;
    std::map<std::string, nlohmann::json> set_; // the entries of the manager, by slice_key
};

} // namespace nsacf
