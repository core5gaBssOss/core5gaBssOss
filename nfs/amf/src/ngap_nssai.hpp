#pragma once

#include <cstdlib>

#include "ngap_core/ngap_codec.hpp"

extern "C" {
#include <AllowedNSSAI-Item.h>
#include <AllowedNSSAI.h>
#include <S-NSSAI.h>
}
#include "nssai.hpp"

namespace amf::ngap {

inline void set_s_nssai(S_NSSAI_t& out, const SNssaiBytes& slice) {
    OCTET_STRING_fromBuf(&out.sST, reinterpret_cast<const char*>(&slice.sst), 1);
    if (slice.sd.has_value()) {
        OCTET_STRING_fromBuf(
            &::ngap::ensure(out.sD), reinterpret_cast<const char*>(slice.sd->data()), 3);
    }
}

// Allowed NSSAI, TS 38.413 9.3.1.31. The caller frees `out`'s contents.
inline void set_allowed_nssai(AllowedNSSAI_t& out, const Nssai& allowed) {
    for (const auto& slice : allowed) {
        auto* item = static_cast<AllowedNSSAI_Item_t*>(std::calloc(1, sizeof(AllowedNSSAI_Item_t)));
        set_s_nssai(::ngap::ensure(item->s_NSSAI), slice);
        ASN_SEQUENCE_ADD(&out.list, item);
    }
}

} // namespace amf::ngap
