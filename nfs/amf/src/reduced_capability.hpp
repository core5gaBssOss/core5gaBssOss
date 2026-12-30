#pragma once

#include <string>

struct ConcreteProtocolIE_Container; // asn1c

// ADR-0983, TS 23.501 5.41: simple devices, such as watches and sensors, use NR RedCap or NR
// eRedCap. The gNB says so when such a phone connects, and the network treats it as a RAT type of
// its own, for prices and policies.
namespace amf {

// The RatType (TS29571_CommonData.yaml) of a phone at a gNB: "NR_REDCAP" or "NR_EREDCAP" when the
// INITIAL UE MESSAGE or the PATH SWITCH REQUEST has the indication, else "NR".
std::string nr_rat_type(const ConcreteProtocolIE_Container* ies);

// Its member in the "registration" of a UE context.
constexpr const char* kNrRatType = "nrRatType";

} // namespace amf
