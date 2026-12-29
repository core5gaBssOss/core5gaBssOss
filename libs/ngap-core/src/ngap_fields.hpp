#pragma once

// What warning.cpp and aiot.cpp write and read alike.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "ngap_core/ngap_codec.hpp"
#include "ngap_core/warning.hpp"

extern "C" {
#include <BIT_STRING.h>
#include <OCTET_STRING.h>
}

namespace ngap::fields {

using Bytes = std::vector<std::uint8_t>;
using warning::Plmn;

inline void fill(OCTET_STRING_t& out, const Bytes& octets) {
    OCTET_STRING_fromBuf(
        &out, reinterpret_cast<const char*>(octets.data()), static_cast<int>(octets.size()));
}

// The low `bits` of `value`, left-justified in whole octets.
inline void fill(BIT_STRING_t& out, std::uint64_t value, int bits) {
    const int octets = (bits + 7) / 8;
    out.buf = static_cast<std::uint8_t*>(std::calloc(1, static_cast<std::size_t>(octets)));
    out.size = static_cast<std::size_t>(octets);
    out.bits_unused = octets * 8 - bits;
    value <<= out.bits_unused;
    for (int i = octets - 1; i >= 0; --i, value >>= 8) {
        out.buf[i] = static_cast<std::uint8_t>(value);
    }
}
inline std::uint64_t number(const BIT_STRING_t& in) {
    std::uint64_t out = 0;
    for (std::size_t i = 0; i < in.size && i < 8; ++i) {
        out = out << 8 | in.buf[i];
    }
    return out >> in.bits_unused;
}

inline bool digits(const std::string& text, std::size_t least, std::size_t most) {
    return text.size() >= least && text.size() <= most &&
           std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}
inline bool usable(const Plmn& plmn) {
    return digits(plmn.mcc, 3, 3) && digits(plmn.mnc, 2, 3);
}

// 9.3.3.5
inline Bytes octets_of(const Plmn& plmn) {
    const auto digit = [](char c) { return static_cast<std::uint8_t>(c - '0'); };
    const bool three = plmn.mnc.size() == 3;
    const auto last = [&](std::size_t i) { return digit(plmn.mnc[three ? i + 1 : i]); };
    return {static_cast<std::uint8_t>(digit(plmn.mcc[1]) << 4 | digit(plmn.mcc[0])),
            static_cast<std::uint8_t>((three ? digit(plmn.mnc[0]) : 0xF) << 4 | digit(plmn.mcc[2])),
            static_cast<std::uint8_t>(last(1) << 4 | last(0))};
}
inline Plmn plmn_of(const OCTET_STRING_t& in) {
    if (in.size != 3) {
        return {};
    }
    const auto digit = [&](int octet, int shift) {
        return static_cast<char>('0' + ((in.buf[octet] >> shift) & 0xF));
    };
    Plmn out{{digit(0, 0), digit(0, 4), digit(1, 0)}, {digit(2, 0), digit(2, 4)}};
    if (in.buf[1] >> 4 != 0xF) {
        out.mnc.insert(out.mnc.begin(), digit(1, 4));
    }
    return out;
}

template <typename T> T* allocate() {
    return static_cast<T*>(std::calloc(1, sizeof(T)));
}

// Adds the IE and frees `value`.
template <typename T>
inline void add(ConcreteProtocolIE_Container_t*& ies,
                long id,
                long criticality,
                asn_TYPE_descriptor_t& type,
                T value) {
    add_ie(ies, make_ie(id, criticality, &type, &value));
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &value);
}

template <typename T>
std::shared_ptr<T>
decoded(const ConcreteProtocolIE_Container_t* ies, long id, asn_TYPE_descriptor_t& type) {
    const auto* ie = find_ie(ies, id);
    return {ie == nullptr ? nullptr : static_cast<T*>(decode_ie_value(&type, *ie)), [&type](T* p) {
                if (p != nullptr) {
                    ASN_STRUCT_FREE(type, p);
                }
            }};
}

} // namespace ngap::fields
