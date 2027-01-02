#include "protocol_attributes.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

#include "diameter_core/avp.hpp"
#include "diameter_core/avp_names.hpp"
#include "diameter_core/dictionary.hpp"
#include "tbcd_core/tbcd.hpp"
#include "tcap_core/ber.hpp"

namespace chf {
namespace {

// An AVP's data is bytes on the wire; its type is only known from a dictionary. ADR-0351 added a
// real name<->code dictionary (TS 32.299 V19.0.0), but that names the AVP, not its encoding -- the
// value is still offered in the forms a scope could plausibly need, and the operator picks the one
// matching their own network:
//
//   * the UTF-8 string, when every byte is printable (APNs, Service-Context-Id, MSISDNs)
//   * the unsigned 32-bit integer, when the value is exactly 4 bytes (Rating-Group, enums)
//
// Offering both rather than guessing one is the honest choice: a wrong type guess would make a
// tariff match nothing, silently, and the operator would have no way to see why.
bool printable(const std::vector<std::uint8_t>& data) {
    if (data.empty()) {
        return false;
    }
    return std::all_of(data.begin(), data.end(), [](std::uint8_t b) {
        return b == '\t' || b == ' ' || (b >= 0x21 && b < 0x7f);
    });
}

std::string numeric_segment(const diameter_core::Avp& avp) {
    // Vendor-specific AVPs carry the vendor id, because code 21 from 3GPP and code 21 from another
    // vendor are different attributes and must not collide into one scope key.
    return avp.vendor_id != 0
               ? "avp." + std::to_string(avp.vendor_id) + "." + std::to_string(avp.code)
               : "avp." + std::to_string(avp.code);
}

// ADR-0351: the AVP's real name when this project's dictionary carries it, and the numeric segment
// when it does not. Falling back to the numeric segment (rather than to an empty string) is what
// keeps a named path well-formed when an unnamed AVP sits between two named ones: the path stays
// "Gy.Service-Information.avp.10415.9999.PS-Information", never "Gy.Service-Information..".
std::string named_segment(const diameter_core::Avp& avp) {
    const auto name = diameter_core::avp_name(avp.vendor_id, avp.code);
    return name.empty() ? numeric_segment(avp) : std::string(name);
}

std::string to_hex(const std::vector<std::uint8_t>& bytes) {
    static constexpr char kDigits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const auto b : bytes) {
        out.push_back(kDigits[b >> 4]);
        out.push_back(kDigits[b & 0x0f]);
    }
    return out;
}

// `is_group`: its data is AVPs, which have names of their own.
void emit(nlohmann::json& out,
          const std::string& key,
          const diameter_core::Avp& avp,
          bool is_group) {
    const bool text = printable(avp.data);
    if (text) {
        out[key] = std::string(avp.data.begin(), avp.data.end());
    }
    if (avp.data.size() == 4 || (avp.data.size() == 8 && !is_group)) {
        std::uint64_t v = 0;
        for (const auto octet : avp.data) {
            v = v << 8 | octet;
        }
        out[key + (avp.data.size() == 4 ? ".u32" : ".u64")] = v;
    }
    if (!text && !is_group && !avp.data.empty()) { // ADR-1042: addresses, times, locations
        out[key + ".hex"] = to_hex(avp.data);
    }
}

void add_avps(const std::vector<diameter_core::Avp>& avps,
              const std::string& numeric_prefix,
              const std::string& named_prefix,
              nlohmann::json& out,
              int depth);

// Two prefixes are carried through the recursion rather than one, so every AVP is reachable by
// BOTH a fully-numeric path and a named path -- exactly two paths per AVP, not two per level.
// Branching per level would make a depth-3 grouped AVP produce eight spellings of the same value,
// which is real cost on the charging hot path for no extra reach.
void add_avp(const diameter_core::Avp& avp,
             const std::string& numeric_key,
             const std::string& named_key,
             nlohmann::json& out,
             int depth) {
    // Grouped AVPs: decode and walk, so a nested Service-Identifier inside an MSCC is scopable.
    // Depth-bounded -- a malformed or hostile message must not turn one charging request into
    // unbounded work on the hot path.
    const auto nested =
        depth > 0 && avp.data.size() >= 8 ? diameter_core::decode_avps(avp.data) : std::nullopt;
    emit(out, numeric_key, avp, nested.has_value());
    // The numeric key is always present, so a name this dictionary lacks costs nothing and a name
    // it has is purely additive. `charging_scope_matches` (ADR-0303) looks up only the keys an
    // offering's own scope names, so extra keys can never change which offerings already matched.
    if (named_key != numeric_key) {
        emit(out, named_key, avp, nested.has_value());
    }
    if (nested.has_value()) {
        add_avps(*nested, numeric_key, named_key, out, depth - 1);
    }
}

// ADR-1042: one that comes more than once also has its place, ".0", ".1"; without it, the last.
void add_avps(const std::vector<diameter_core::Avp>& avps,
              const std::string& numeric_prefix,
              const std::string& named_prefix,
              nlohmann::json& out,
              int depth) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<int, int>> seen; // so far, in all
    for (const auto& avp : avps) {
        ++seen[{avp.vendor_id, avp.code}].second;
    }
    for (const auto& avp : avps) {
        const auto numeric = numeric_prefix + "." + numeric_segment(avp);
        const auto named = named_prefix + "." + named_segment(avp);
        add_avp(avp, numeric, named, out, depth);
        if (auto& [so_far, in_all] = seen[{avp.vendor_id, avp.code}]; in_all > 1) {
            const auto place = "." + std::to_string(so_far++);
            add_avp(avp, numeric + place, named + place, out, depth);
        }
    }
}

// The parameters of InitialDPArg (TS 29.078 V19.0.0 clause 6.1.1) and of the types inside it
// (LocationInformation, SubscriberState: TS 29.002 V19.1.0 clause 17.7), by their tags.
enum class CapType : std::uint8_t {
    kOctets,
    kNumber,  // INTEGER or ENUMERATED
    kAddress, // one octet with type and plan, then the digits (TS 24.008, TS 29.002)
};
struct CapName {
    const char* name;
    CapType type = CapType::kOctets;
};
const std::map<std::string, CapName, std::less<>>& cap_names() {
    static const std::map<std::string, CapName, std::less<>> kNames{
        {"0", {"serviceKey", CapType::kNumber}},
        {"2", {"calledPartyNumber"}},
        {"3", {"callingPartyNumber"}},
        {"5", {"callingPartysCategory"}},
        {"7", {"cGEncountered", CapType::kNumber}},
        {"8", {"iPSSPCapabilities"}},
        {"10", {"locationNumber"}},
        {"12", {"originalCalledPartyID"}},
        {"15", {"extensions"}},
        {"17", {"cause"}},
        {"23", {"highLayerCompatibility"}},
        {"25", {"additionalCallingPartyNumber"}},
        {"27", {"bearerCapability"}},
        {"28", {"eventTypeBCSM", CapType::kNumber}},
        {"29", {"redirectingPartyID"}},
        {"30", {"redirectionInformation"}},
        {"32", {"serviceInteractionIndicatorsTwo"}},
        {"37", {"carrier"}},
        {"45", {"cug-Index", CapType::kNumber}},
        {"46", {"cug-Interlock"}},
        {"47", {"cug-OutgoingAccess"}},
        {"50", {"iMSI"}},
        {"51", {"subscriberState"}},
        {"51.0", {"assumedIdle"}},
        {"51.1", {"camelBusy"}},
        {"51.2", {"notProvidedFromVLR"}},
        {"52", {"locationInformation"}},
        {"52.0", {"geographicalInformation"}},
        {"52.1", {"vlr-number", CapType::kAddress}},
        {"52.2", {"locationNumber"}},
        {"52.3", {"cellGlobalIdOrServiceAreaIdOrLAI"}},
        {"52.3.0", {"cellGlobalIdOrServiceAreaIdFixedLength"}},
        {"52.3.1", {"laiFixedLength"}},
        {"52.5", {"selectedLSA-Id"}},
        {"52.6", {"msc-Number", CapType::kAddress}},
        {"52.7", {"geodeticInformation"}},
        {"52.8", {"currentLocationRetrieved"}},
        {"52.9", {"sai-Present"}},
        {"52.10", {"locationInformationEPS"}},
        {"52.11", {"userCSGInformation"}},
        {"53", {"ext-basicServiceCode"}},
        {"53.2", {"ext-BearerService"}},
        {"53.3", {"ext-Teleservice"}},
        {"54", {"callReferenceNumber"}},
        {"55", {"mscAddress", CapType::kAddress}},
        {"56", {"calledPartyBCDNumber", CapType::kAddress}},
        {"57", {"timeAndTimezone"}},
        {"58", {"callForwardingSS-Pending"}},
        {"59", {"initialDPArgExtension"}},
        {"59.0", {"gmscAddress", CapType::kAddress}},
        {"59.1", {"forwardingDestinationNumber"}},
        {"59.2", {"ms-Classmark2"}},
        {"59.3", {"iMEI"}},
        {"59.4", {"supportedCamelPhases"}},
        {"59.5", {"offeredCamel4Functionalities"}},
        {"59.6", {"bearerCapability2"}},
        {"59.7", {"ext-basicServiceCode2"}},
        {"59.8", {"highLayerCompatibility2"}},
        {"59.9", {"lowLayerCompatibility"}},
        {"59.10", {"lowLayerCompatibility2"}},
        {"59.11", {"enhancedDialledServicesAllowed"}},
        {"59.12", {"uu-Data"}},
        {"59.13", {"collectInformationAllowed"}},
        {"59.14", {"releaseCallArgExtensionAllowed"}},
    };
    return kNames;
}

// One without a name in the table has its tag: "CAP.locationInformation.10.1.hex"; a tag that is
// not context-specific has its class in front: "u2" is universal 2, INTEGER.
void add_cap(const std::vector<tcap_core::Tlv>& parameters,
             const std::string& tags,
             const std::string& prefix,
             nlohmann::json& out,
             int depth) {
    for (const auto& one : parameters) {
        const bool context = one.tag_class == tcap_core::TagClass::kContext;
        const auto tag = tags + (context ? "" : "u") + std::to_string(one.tag_number);
        const auto known = cap_names().find(tag);
        const auto key = prefix + "." +
                         (known != cap_names().end() ? std::string(known->second.name)
                                                     : tag.substr(tags.size()));
        if (one.constructed) {
            if (const auto inside = depth > 0 ? tcap_core::decode_tlvs(one.value) : std::nullopt;
                inside.has_value()) {
                add_cap(*inside, tag + ".", key, out, depth - 1);
            }
            continue;
        }
        if (one.value.empty()) { // NULL: that it is there is all it says
            out[key] = true;
            continue;
        }
        const auto type = known != cap_names().end() ? known->second.type : CapType::kOctets;
        if (type == CapType::kNumber) {
            if (const auto number = tcap_core::decode_integer(one.value); number.has_value()) {
                out[key] = *number;
            }
            continue;
        }
        out[key + ".hex"] = to_hex(one.value);
        if (type == CapType::kAddress) {
            out[key + ".digits"] = tbcd_core::decode_tbcd({one.value.begin() + 1, one.value.end()});
        }
    }
}

} // namespace

nlohmann::json gy_attributes(const std::vector<diameter_core::Avp>& avps, const std::string& supi) {
    nlohmann::json out = nlohmann::json::object();
    // The protocol itself is scopable, so an operator can price legacy traffic differently from
    // 5G without having to find a distinguishing AVP.
    out["protocol"] = "Gy";
    out["chargingInformationType"] = "Gy";
    if (!supi.empty()) {
        out["subscriberIdentifier"] = supi;
    }
    add_avps(avps, "Gy", "Gy", out, 6);
    return out;
}

bool is_ims_service_context(const std::string& service_context_id) {
    const std::string suffix = diameter_core::dictionary::Ro::kImsServiceContext;
    return service_context_id.size() >= suffix.size() &&
           service_context_id.compare(
               service_context_id.size() - suffix.size(), suffix.size(), suffix) == 0;
}

namespace {

const diameter_core::Avp* find_3gpp(const std::vector<diameter_core::Avp>& avps,
                                    std::uint32_t code) {
    return diameter_core::find_avp(avps, code, diameter_core::dictionary::Ro::kVendorId);
}

std::optional<std::string> utf8(const diameter_core::Avp& avp) {
    return diameter_core::decode_octet_string(avp.data);
}

// TS 32.299 7.2.177 Role-Of-Node -> TS 32.291 RoleOfIMSNode.
std::optional<std::string> role_of_node(std::int32_t value) {
    switch (value) {
        case 0:
            return "ORIGINATING";
        case 1:
            return "TERMINATING";
        case 2:
            return "FORWARDING";
        default:
            return std::nullopt;
    }
}

// TS 32.299 7.2.113 Node-Functionality (0 to 21) -> TS 32.291 IMSNodeFunctionality, whose first
// 22 values are the same list in the same order (PROXY for "Proxy Function").
std::optional<std::string> node_functionality(std::int32_t value) {
    static constexpr const char* kNames[] = {
        "S_CSCF", "P_CSCF", "I_CSCF", "MRFC",   "MGCF", "BGCF",    "AS", "IBCF",
        "S-GW",   "P-GW",   "HSGW",   "E-CSCF", "MME",  "TRF",     "TF", "ATCF",
        "PROXY",  "EPDG",   "TDF",    "TWAG",   "SCEF", "IWK_SCEF"};
    if (value < 0 || value >= static_cast<std::int32_t>(std::size(kNames))) {
        return std::nullopt;
    }
    return kNames[value];
}

} // namespace

nlohmann::json ims_charging_information(const std::vector<diameter_core::Avp>& avps) {
    namespace ro = diameter_core::dictionary::Ro;
    nlohmann::json out = nlohmann::json::object();
    const auto* service = find_3gpp(avps, ro::kServiceInformation);
    const auto service_avps =
        service != nullptr ? diameter_core::decode_avps(service->data) : std::nullopt;
    const auto* ims =
        service_avps.has_value() ? find_3gpp(*service_avps, ro::kImsInformation) : nullptr;
    const auto ims_avps = ims != nullptr ? diameter_core::decode_avps(ims->data) : std::nullopt;
    if (!ims_avps.has_value()) {
        return out;
    }
    if (const auto* a = find_3gpp(*ims_avps, ro::kRoleOfNode); a != nullptr) {
        if (const auto v = diameter_core::decode_integer32(a->data); v.has_value()) {
            if (const auto name = role_of_node(*v); name.has_value()) {
                out["roleOfNode"] = *name;
            }
        }
    }
    if (const auto* a = find_3gpp(*ims_avps, ro::kNodeFunctionality); a != nullptr) {
        if (const auto v = diameter_core::decode_integer32(a->data); v.has_value()) {
            if (const auto name = node_functionality(*v); name.has_value()) {
                out["iMSNodeFunctionality"] = *name;
            }
        }
    }
    nlohmann::json calling = nlohmann::json::array();
    for (const auto& a : *ims_avps) {
        if (a.code == ro::kCallingPartyAddress && a.vendor_id == ro::kVendorId) {
            if (const auto v = utf8(a); v.has_value()) {
                calling.push_back(*v);
            }
        }
    }
    if (!calling.empty()) {
        out["callingPartyAddresses"] = calling;
    }
    if (const auto* a = find_3gpp(*ims_avps, ro::kCalledPartyAddress); a != nullptr) {
        if (const auto v = utf8(*a); v.has_value()) {
            out["calledPartyAddress"] = *v;
        }
    }
    if (const auto* a = find_3gpp(*ims_avps, ro::kImsChargingIdentifier); a != nullptr) {
        if (const auto v = utf8(*a); v.has_value()) {
            out["imsChargingIdentifier"] = *v;
        }
    }
    return out;
}

nlohmann::json ro_attributes(const std::vector<diameter_core::Avp>& avps, const std::string& supi) {
    nlohmann::json out = nlohmann::json::object();
    out["protocol"] = "Ro";
    out["chargingInformationType"] = "IMS";
    if (!supi.empty()) {
        out["subscriberIdentifier"] = supi;
    }
    add_avps(avps, "Ro", "Ro", out, 6);
    if (auto ims = ims_charging_information(avps); !ims.empty()) {
        out["_chargingInformationPayload"] = nlohmann::json{{"IMS", std::move(ims)}};
    }
    return out;
}

nlohmann::json cap_attributes(std::int32_t service_key,
                              const std::vector<std::uint8_t>& called_party_number,
                              const std::optional<std::vector<std::uint8_t>>& calling_party_number,
                              const std::string& supi,
                              const std::vector<tcap_core::Tlv>& parameters) {
    nlohmann::json out = nlohmann::json::object();
    out["protocol"] = "CAP";
    out["chargingInformationType"] = "CAP";
    if (!supi.empty()) {
        out["subscriberIdentifier"] = supi;
    }
    // Named directly: these come from this project's own cap_core, which was built against
    // vendored CAMEL material, so naming them invents nothing. serviceKey is an ASN.1 INTEGER and
    // is emitted as one.
    out["CAP.serviceKey"] = service_key;
    // The party numbers are opaque octets here, and cap_operations.hpp says so for a real reason:
    // this repository has no decoder for CalledPartyNumber's own nature-of-address + TBCD layout.
    // They are offered as the raw wire bytes in hex rather than as digits, because a wrong decode
    // would silently scope a tariff onto the wrong calls -- and a reader would take the digits for
    // an E.164 number and never check. Hex is honest about being undecoded.
    if (!called_party_number.empty()) {
        out["CAP.calledPartyNumber.hex"] = to_hex(called_party_number);
    }
    if (calling_party_number.has_value() && !calling_party_number->empty()) {
        out["CAP.callingPartyNumber.hex"] = to_hex(*calling_party_number);
    }
    add_cap(parameters, "", "CAP", out, 6); // ADR-1042
    return out;
}

} // namespace chf
