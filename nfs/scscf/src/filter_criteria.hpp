#pragma once

// ADR-0840: initial filter criteria (iFC) of the served user, TS 29.228 V19 Annex B and the
// TS 29.562 V19.6.0 Ifcs/Ifc/TriggerPoint/Spt schemas (TS29562_Nhss_imsSDM.yaml,
// specs/5G_APIs-REL-19). Which application servers a request goes to, in priority order, before
// the S-CSCF routes it on (TS 24.229 V19.7.0 5.4.3.2 steps 3 and 5, 5.4.3.3 steps 3 and 4).
//
// Matching per TS 29.228 V19.2.0 B.2.2, B.2.3, Annex C and table F.1: a missing trigger point
// triggers unconditionally; CNF is an AND of ORed groups, DNF an OR of ANDed groups; every pattern
// is a POSIX extended regular expression (std::regex::extended), searched in the value.
//
// DISCLOSED, not built:
//   * Spt regType (REGISTER triggers, third-party registration): REGISTER does not come through
//     here, so an Spt that only names a registration type never matches.
//   * SWS/LWS folding before a header is matched (table F.1): reSIProcate hands over header values
//     already unfolded, which covers the common case only.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "TS29562_Nhss_imsSDM.hpp"

namespace resip {
class SipMessage;
}

namespace scscf {

// Shared iFC sets (TS 29.228 6.3.24 / the cscfFilterSetIdList of TS 29.562): the HSS sends only the
// set's number, the S-CSCF holds its content. Operator configuration ("shared_ifc_sets").
using SharedIfcSets = std::map<std::int64_t, std::vector<sbi_gen::Ifc>>;

// The ordered list of 5.4.3.2 step 3: the user's own iFCs and those of its shared sets, lowest
// priority value first (TS 29.228 B.2.2: "the lower the number the higher the priority").
// A set number the configuration lacks is skipped.
std::vector<sbi_gen::Ifc> ordered_ifcs(const std::vector<sbi_gen::Ifc>& own,
                                       const std::vector<std::int64_t>& shared_sets,
                                       const SharedIfcSets& configured);

// Whether the request matches the trigger point, for the session case (a RequestDirection value).
// No trigger point matches every request (TS 29.228 B.2.2: an iFC without one is unconditional).
bool matches(const std::optional<sbi_gen::TriggerPoint>& trigger,
             const resip::SipMessage& request,
             const std::string& session_case);

} // namespace scscf
