#include "ngap_core/ngap_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <span>
#include <string_view>

#include "ngap_core/ngap_codec.hpp"
#include "ngap_names.hpp"

extern "C" {
#include <BIT_STRING.h>
#include <BOOLEAN.h>
#include <ENUMERATED.h>
#include <INTEGER.h>
#include <InitiatingMessage.h>
#include <NativeEnumerated.h>
#include <NativeInteger.h>
#include <OCTET_STRING.h>
#include <OPEN_TYPE.h>
#include <PrintableString.h>
#include <SuccessfulOutcome.h>
#include <UTF8String.h>
#include <UnsuccessfulOutcome.h>
#include <VisibleString.h>
#include <asn_SET_OF.h>
#include <constr_CHOICE.h>
#include <constr_SEQUENCE.h>
#include <constr_SEQUENCE_OF.h>
}

namespace ngap {

using nlohmann::json;

namespace {

std::string hex(std::span<const std::uint8_t> bytes) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const auto byte : bytes) {
        out += kDigits[byte >> 4];
        out += kDigits[byte & 0x0F];
    }
    return out;
}

// TS 38.413 9.3.3.5: digits swapped, 0xF for a third digit of the MNC that is not there.
std::string plmn(const std::string& octets) {
    std::string out{octets[1], octets[0], octets[3], '-', octets[5], octets[4]};
    if (octets[2] != 'f') {
        out += octets[2];
    }
    return out;
}

json value_of(const asn_TYPE_descriptor_t& type, const void* value);

// The value of `type` that is encoded in `bytes`.
json decoded(const asn_TYPE_descriptor_t& type, const OCTET_STRING_t& bytes) {
    void* value = decode_value(&type, {bytes.buf, bytes.buf + bytes.size});
    if (value == nullptr) {
        return {};
    }
    auto out = value_of(type, value);
    ASN_STRUCT_FREE(type, value);
    return out;
}

json elements_of(const ConcreteProtocolIE_Container_t& container) {
    json out = json::object();
    for (int i = 0; i < container.list.count; ++i) {
        const auto& ie = *container.list.array[i];
        const auto known = names::kElements.find(ie.id);
        if (known == names::kElements.end()) {
            continue;
        }
        const auto& element = known->second;
        json value;
        if (element.packed) {
            if (void* outer = decode_ie_value(&asn_DEF_OCTET_STRING, ie); outer != nullptr) {
                value = decoded(*element.type, *static_cast<const OCTET_STRING_t*>(outer));
                ASN_STRUCT_FREE(asn_DEF_OCTET_STRING, outer);
            }
        } else {
            value = decoded(*element.type, ie.value);
        }
        if (!value.is_null()) {
            out[std::string(element.name)] = std::move(value);
        }
    }
    return out;
}

json name_of(const asn_TYPE_descriptor_t& type, long value) {
    const auto* map = static_cast<const asn_INTEGER_specifics_t*>(type.specifics);
    for (int i = 0; map != nullptr && i < map->map_count; ++i) {
        if (map->value2enum[i].nat_value == value) {
            return std::string(map->value2enum[i].enum_name, map->value2enum[i].enum_len);
        }
    }
    return value;
}

const void* member_at(const asn_TYPE_member_t& member, const void* value) {
    const auto* at = static_cast<const std::uint8_t*>(value) + member.memb_offset;
    return (member.flags & ATF_POINTER) != 0 ? *reinterpret_cast<const void* const*>(at) : at;
}

json members_of(const asn_TYPE_descriptor_t& type, const void* value) {
    json out = json::object();
    for (unsigned i = 0; i < type.elements_count; ++i) {
        const auto& member = type.elements[i];
        const void* at = member_at(member, value);
        const std::string_view name = member.name;
        if (at == nullptr || name == "iE-Extensions") {
            continue;
        }
        const auto packed = names::kContained.find(name);
        auto one = packed != names::kContained.end() && member.type->op == &asn_OP_OCTET_STRING
                       ? decoded(*packed->second, *static_cast<const OCTET_STRING_t*>(at))
                       : value_of(*member.type, at);
        if (!one.is_null()) {
            out[std::string(name)] = std::move(one);
        }
    }
    return out;
}

json value_of(const asn_TYPE_descriptor_t& type, const void* value) {
    const auto* op = type.op;
    if (&type == &asn_DEF_ConcreteProtocolIE_Container) {
        return elements_of(*static_cast<const ConcreteProtocolIE_Container_t*>(value));
    }
    if (op == &asn_OP_SEQUENCE) {
        auto out = members_of(type, value);
        if (std::string_view(type.name) == "S-NSSAI" && out.contains("sST")) {
            json slice{{"sst", std::stoi(out.at("sST").get<std::string>(), nullptr, 16)}};
            if (out.contains("sD")) {
                slice["sd"] = out.at("sD");
            }
            return slice;
        }
        return out;
    }
    if (op == &asn_OP_SEQUENCE_OF || op == &asn_OP_SET_OF) {
        json out = json::array();
        const auto& list = *_A_CSET_FROM_VOID(value);
        for (int i = 0; i < list.count; ++i) {
            if (list.array[i] != nullptr) {
                out.push_back(value_of(*type.elements[0].type, list.array[i]));
            }
        }
        return out;
    }
    if (op == &asn_OP_CHOICE || op == &asn_OP_OPEN_TYPE) {
        const auto chosen = CHOICE_variant_get_presence(&type, value);
        if (chosen == 0 || chosen > type.elements_count) {
            return {};
        }
        const auto& member = type.elements[chosen - 1];
        const void* at = member_at(member, value);
        if (at == nullptr || std::string_view(member.name) == "choice-Extensions") {
            return {};
        }
        return json{{member.name, value_of(*member.type, at)}};
    }
    if (op == &asn_OP_NativeEnumerated) {
        return name_of(type, *static_cast<const long*>(value));
    }
    if (op == &asn_OP_NativeInteger) {
        const auto* map = static_cast<const asn_INTEGER_specifics_t*>(type.specifics);
        const auto number = *static_cast<const long*>(value);
        return map != nullptr && map->field_unsigned != 0 ? json(static_cast<unsigned long>(number))
                                                          : json(number);
    }
    if (op == &asn_OP_INTEGER || op == &asn_OP_ENUMERATED) {
        std::intmax_t number = 0;
        if (asn_INTEGER2imax(static_cast<const INTEGER_t*>(value), &number) != 0) {
            return {};
        }
        return op == &asn_OP_ENUMERATED ? name_of(type, number) : json(number);
    }
    if (op == &asn_OP_BOOLEAN) {
        return *static_cast<const BOOLEAN_t*>(value) != 0;
    }
    if (op == &asn_OP_BIT_STRING) { // the bits from the left, as TS 29.571 writes a cell identity
        const auto& bits = *static_cast<const BIT_STRING_t*>(value);
        const std::size_t count = bits.size * 8 - static_cast<std::size_t>(bits.bits_unused);
        std::string out;
        const std::size_t lead = (4 - count % 4) % 4;
        unsigned digit = 0;
        for (std::size_t i = 0; i < count; ++i) {
            digit = digit << 1 | (bits.buf[i / 8] >> (7 - i % 8) & 1U);
            if ((i + lead) % 4 == 3) {
                out += "0123456789abcdef"[digit];
                digit = 0;
            }
        }
        return out;
    }
    if (op == &asn_OP_PrintableString || op == &asn_OP_VisibleString || op == &asn_OP_UTF8String) {
        const auto& text = *static_cast<const OCTET_STRING_t*>(value);
        std::string out(reinterpret_cast<const char*>(text.buf), text.size);
        const bool plain =
            std::ranges::all_of(out, [](char c) { return static_cast<unsigned char>(c) >= 0x20; });
        try {
            static_cast<void>(json(out).dump()); // throws for what is no UTF-8
        } catch (const json::exception&) {
            return {};
        }
        return plain ? json(out) : json();
    }
    if (op == &asn_OP_OCTET_STRING) {
        const auto& octets = *static_cast<const OCTET_STRING_t*>(value);
        auto out = hex({octets.buf, octets.size});
        return std::string_view(type.name) == "PLMNIdentity" && out.size() == 6 ? plmn(out) : out;
    }
    return {};
}

// Enters `type` and what is in it into `types`. Its name there, or null for a value.
json listed(const asn_TYPE_descriptor_t& type, json& types) {
    const auto* op = type.op;
    const bool list = op == &asn_OP_SEQUENCE_OF || op == &asn_OP_SET_OF;
    const bool choice = op == &asn_OP_CHOICE || op == &asn_OP_OPEN_TYPE;
    if ((!list && !choice && op != &asn_OP_SEQUENCE) ||
        &type == &asn_DEF_ConcreteProtocolIE_Container) {
        return {};
    }
    // Types inside others have the name of their member, which is not unique.
    const auto name = std::string(type.name) + "@" + std::to_string([&] {
                          static std::map<const asn_TYPE_descriptor_t*, std::size_t> numbers;
                          return numbers.try_emplace(&type, numbers.size()).first->second;
                      }());
    if (types.contains(name)) {
        return name;
    }
    types[name] = json::object();
    if (std::string_view(type.name) == "S-NSSAI") {
        types[name] = {{"sst", nullptr}, {"sd", nullptr}};
        return name;
    }
    if (list) {
        auto entry = listed(*type.elements[0].type, types);
        types[name]["0"] = std::move(entry);
        return name;
    }
    for (unsigned i = 0; i < type.elements_count; ++i) {
        const auto& member = type.elements[i];
        const std::string_view called = member.name;
        if (called == "iE-Extensions" || called == "choice-Extensions") {
            continue;
        }
        const auto packed = names::kContained.find(called);
        auto inside =
            listed(packed != names::kContained.end() && member.type->op == &asn_OP_OCTET_STRING
                       ? *packed->second
                       : *member.type,
                   types);
        types[name][std::string(called)] = std::move(inside);
    }
    return name;
}

} // namespace

json parameters() {
    json types = json::object();
    json messages = json::object();
    for (const auto& message : names::kMessages) {
        json inside = json::object();
        for (const auto& [of, id] : names::kElementsOf) {
            if (of == message.name) {
                const auto& element = names::kElements.at(id);
                inside[std::string(element.name)] = listed(*element.type, types);
            }
        }
        types[std::string(message.name)] = std::move(inside);
        messages[std::string(message.name)] = message.name;
    }
    return {{"messages", messages}, {"types", types}};
}

std::string message_name(const NGAP_PDU_t& pdu) {
    long code = -1;
    if (pdu.present == NGAP_PDU_PR_initiatingMessage) {
        code = pdu.choice.initiatingMessage->procedureCode;
    } else if (pdu.present == NGAP_PDU_PR_successfulOutcome) {
        code = pdu.choice.successfulOutcome->procedureCode;
    } else if (pdu.present == NGAP_PDU_PR_unsuccessfulOutcome) {
        code = pdu.choice.unsuccessfulOutcome->procedureCode;
    }
    const auto it = std::ranges::find_if(names::kMessages, [&](const names::Message& one) {
        return one.procedure_code == code && one.kind == static_cast<int>(pdu.present);
    });
    return it == names::kMessages.end() ? "" : std::string(it->name);
}

json message_json(const NGAP_PDU_t& pdu) {
    if (message_name(pdu).empty()) {
        return json::object();
    }
    // NGAP-PDU, initiatingMessage, value, the message, protocolIEs
    auto out = value_of(asn_DEF_NGAP_PDU, &pdu);
    for (int depth = 0; depth < 5 && out.is_object(); ++depth) {
        if (const auto it = out.find("protocolIEs"); it != out.end()) {
            return *it;
        }
        const auto it = std::ranges::find_if(out, [](const json& one) { return one.is_object(); });
        if (it == out.end()) {
            break;
        }
        out = json(*it);
    }
    return json::object();
}

std::optional<std::string> unknown_parameter(const std::string& message,
                                             const std::string& json_pointer) {
    if (std::ranges::none_of(names::kMessages,
                             [&](const names::Message& one) { return one.name == message; })) {
        return "NGAP has no message " + message + " that can be read here";
    }
    const auto element = json_pointer.substr(0, json_pointer.find('/', 1));
    if (std::ranges::none_of(names::kElementsOf, [&](const auto& one) {
            return one.first == message &&
                   "/" + std::string(names::kElements.at(one.second).name) == element;
        })) {
        return message + " has no element " + (element.empty() ? "" : element.substr(1));
    }
    return std::nullopt;
}

} // namespace ngap
