// ADR-0930: the GTPv2-C messages that an MME sends the AMF on N26 (TS 29.274). Beyond memory
// errors, what was read and is written again must read the same.
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "gtpv2c_core/message.hpp"
#include "gtpv2c_core/mm_context.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (const auto decoded = gtpv2c::decode({data, size}); decoded.message.has_value()) {
        if (gtpv2c::decode(gtpv2c::encode(*decoded.message)).message != decoded.message) {
            std::abort();
        }
        for (const auto& ie : decoded.message->ies) {
            (void)gtpv2c::decode_imsi(ie.value);
            (void)gtpv2c::decode_cause(ie.value);
            (void)gtpv2c::decode_f_teid(ie.value);
            (void)gtpv2c::decode_guti(ie.value);
            (void)gtpv2c::decode_complete_request(ie.value);
        }
    }
    if (const auto context = gtpv2c::decode_mm_context({data, data + size}); context.has_value()) {
        if (gtpv2c::decode_mm_context(gtpv2c::encode_mm_context(*context)) != context) {
            std::abort();
        }
    }
    return 0;
}
