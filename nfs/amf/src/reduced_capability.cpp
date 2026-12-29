#include "reduced_capability.hpp"

#include "ngap_core/ngap_codec.hpp"

namespace amf {

std::string nr_rat_type(const ConcreteProtocolIE_Container* ies) {
    // TS 38.413 V19.4.0 9.4.7. Both are enumerations with one value, so an IE that is there says
    // it all; it is not decoded (id-ERedCapIndication is not in our V17.9.0 ASN.1).
    constexpr long kRedCapIndication = 333;
    constexpr long kERedCapIndication = 427;
    if (::ngap::find_ie(ies, kERedCapIndication) != nullptr) {
        return "NR_EREDCAP";
    }
    return ::ngap::find_ie(ies, kRedCapIndication) != nullptr ? "NR_REDCAP" : "NR";
}

} // namespace amf
