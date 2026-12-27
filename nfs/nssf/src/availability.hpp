#pragma once

// Nnssf_NSSAIAvailability (TS 29.531 V19.7.0 clauses 5.3 and 6.2): which tracking areas a record
// covers, what the NSSF authorizes and what a subscriber is told. Pure, no I/O. ADR-0931.

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "TS26510_CommonData_grp.hpp"

namespace nssf {

// Feature numbers of table 6.2.8-1.
inline constexpr int kOnssai = 1; // TA lists and ranges
inline constexpr int kSumod = 2;  // a subscription can be modified

// Whether feature `number` (from 1) is set in a SupportedFeatures string (TS 29.571 5.2.2).
bool has_feature(std::string_view features, int number);
// What both sides support, or all of ours when the consumer states nothing (TS 29.500 6.6.2).
// `ours` is one hexadecimal digit.
std::string common_features(const std::optional<std::string>& theirs, char ours);

// Whether a TaiRange (TS 29.510 6.1.6.2.28) contains the TAI.
bool tai_in_range(const nlohmann::json& tai, const nlohmann::json& tai_range);
// Whether a SupportedNssaiAvailabilityData or an AuthorizedNssaiAvailabilityData is about the TAI,
// by its `tai`, `taiList` or `taiRangeList`.
bool covers(const nlohmann::json& entry, const nlohmann::json& tai);

// ADR-0934: S-NSSAIs that phones of other networks may not use here, setting `slice_restrictions`.
class SliceRestrictions {
public:
    SliceRestrictions() = default;
    // `setting`: RestrictedSnssai members and, for a part of the network, `taiList` and
    // `taiRangeList`. `partners`: the PLMNs that `roamingRestriction` stands for. Throws
    // std::invalid_argument.
    SliceRestrictions(nlohmann::json setting, std::vector<nlohmann::json> partners);

    // The ExtSnssais that a phone of this network may not use in this tracking area.
    std::vector<nlohmann::json> of(const nlohmann::json& home_plmn,
                                   const std::optional<sbi_gen::Tai_CommonData>& tai) const;
    // An AuthorizedNssaiAvailabilityData with its `restrictedSnssaiList`, one item for each
    // network; more than one entry when its tracking areas differ in it. For a TAC range a rule
    // counts as soon as it meets a part of the range.
    std::vector<nlohmann::json> state(const nlohmann::json& entry,
                                      const std::vector<sbi_gen::Snssai>& catalog) const;

private:
    nlohmann::json rules_ = nlohmann::json::array();
    std::vector<nlohmann::json> partners_;
};

// The authorizedNssaiAvailabilityData for a NssaiAvailabilityInfo: the reported S-NSSAIs that the
// network has. A tracking area without any is left out (5.3.2.2.1).
nlohmann::json authorize(const nlohmann::json& info,
                         const std::vector<sbi_gen::Snssai>& catalog,
                         const SliceRestrictions& restrictions = {});

// ADR-0934, TS 23.501 5.15.14: the NSAGs of these S-NSSAIs that the AMFs reported, with the
// tracking areas they are valid in (none: the whole network, table 6.1.6.2.14-1).
std::vector<sbi_gen::NsagInfo> nsag_infos(const std::vector<nlohmann::json>& availability_infos,
                                          const std::vector<sbi_gen::Snssai>& snssais);

struct Update {
    std::string nf_id;         // the AMF that changed its record
    std::string amf_set;       // its amfSetId, empty: not stated
    nlohmann::json authorized; // array(AuthorizedNssaiAvailabilityData)
};
// The part of an update that a NssfEventSubscriptionCreateData asks for; empty: no notification.
nlohmann::json notification_data(const nlohmann::json& subscription, const Update& update);

} // namespace nssf
