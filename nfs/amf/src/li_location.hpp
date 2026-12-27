#pragma once

// NGAP UserLocationInformation -> li_core::xiri::UserLocation (TS 33.128 clause 6.2.2.2.4 form 1).
//
// This is the AMF-side half of the LI Location path: the li_core::xiri Location codec is built and
// access-network-agnostic, but it deliberately knows nothing of NGAP (the whole point of the
// symbol-hiding in ADR-0364 -- li_core must not see NGAP's 83 colliding type names). The AMF is the
// one binary that hosts BOTH, so the NGAP->xiri translation lives here, next to the NGAP handlers,
// and hands li_core a plain xiri::UserLocation.
//
// Only the two 3GPP access types NGAP's UserLocationInformation carries with a cell identity are
// modelled -- NR (nR-CGI + TAI) and E-UTRA (eUTRA-CGI + TAI) -- matching the xiri codec's own
// modelled floor. userLocationInformationN3IWF and the choice extensions return nullopt (the
// caller then reports no location rather than a fabricated one), a disclosed narrowing.

#include <nlohmann/json_fwd.hpp>

#include <memory>
#include <optional>
#include <string>

#include "TS26510_CommonData_grp.hpp"
#include "li_core/xiri.hpp"

// The NGAP CHOICE, forward-declared so this header stays free of the NGAP generated headers (the
// .cpp includes them); a reference parameter needs only the incomplete type.
struct UserLocationInformation;
struct ConcreteProtocolIE_Container;

namespace amf {

// Translate an NGAP UserLocationInformation into the xiri UserLocation the Location/LocationUpdate/
// IdentifierAssociation xIRIs carry. nullopt when the CHOICE is an unmodelled branch or malformed.
std::optional<li_core::xiri::UserLocation> parse_user_location(const UserLocationInformation& uli);

// ADR-0440: find id-UserLocationInformation (121) in an NGAP message's IE container, PER-decode it
// and translate it with parse_user_location. For the LI hooks on UplinkNASTransport,
// PathSwitchRequest and HandoverNotify, where TS 38.413 makes the IE mandatory. nullopt when the
// container or IE is absent, fails to decode, or is an unmodelled branch -- the caller then emits
// no location-bearing xIRI rather than one with a fabricated location.
std::optional<li_core::xiri::UserLocation>
user_location_from_ies(const ConcreteProtocolIE_Container* container);

// ADR-0884: TS 29.571 N3gaLocation from the UserLocationInformationN3IWF (TS 38.413 9.3.1.16) of a
// message: the UE's address and port as the N3IWF sees them, and the N3IWF's own ID. ADR-0886:
// or from a UserLocationInformationTNGF, with the access point's identity: TS 38.413 leaves the
// contents of the TNAP ID open; one of 6 octets is taken for the BSSID, another one is left out.
// nullopt for a message from a gNB. The optional TAI extension is not read.
std::optional<sbi_gen::UserLocation>
n3ga_location_from_ies(const ConcreteProtocolIE_Container* container, const std::string& n3iwf_id);

// ADR-0933: the way back, for a UE whose message came to another AMF: IEs with the User Location
// Information of an nrLocation of TS 29.571. null when it is none.
std::shared_ptr<ConcreteProtocolIE_Container> location_ies(const nlohmann::json& user_location);

} // namespace amf
