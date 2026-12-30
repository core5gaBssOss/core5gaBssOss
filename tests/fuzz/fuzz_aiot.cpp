// libFuzzer harness for what an Ambient IoT device sends (TS 24.369 7) and for the identifiers of
// TS 23.003 31 that an application asks with (ADR-0979). A message whose message authentication
// code is wrong is not read further, so the octets are also sent well protected.
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "aiot/identity.hpp"
#include "aiot/nas.hpp"
#include "aka_crypto/nas_security.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const aiot::Bytes octets(data, data + size);
    (void)aiot::nas::decode_report(octets);
    (void)aiot::parse_device_id(octets);
    if (const auto filter = aiot::parse_filter(octets); filter.has_value()) {
        (void)aiot::matches(*filter, octets);
        if (aiot::encode_identification(aiot::Filter{octets}).count > size * 8 + 2) {
            std::abort();
        }
    }
    if (const auto what = aiot::decode_identification({.octets = octets, .count = size * 8});
        what.has_value()) {
        const auto again = aiot::decode_identification(aiot::encode_identification(*what));
        if (!again.has_value()) {
            std::abort();
        }
    }
    static const auto keys = aiot::command_keys(aiot::Kaiotf{});
    aiot::Bytes covered{1};
    covered.insert(covered.end(), octets.begin(), octets.end());
    for (const auto way : {aiot::nas::Direction::FromDevice, aiot::nas::Direction::ToDevice}) {
        const auto code =
            aka_crypto::nia2_mac(keys.integrity, 0, 0, static_cast<std::uint8_t>(way), covered);
        aiot::Bytes message{1};
        for (const unsigned shift : {24U, 16U, 8U, 0U}) {
            message.push_back(static_cast<std::uint8_t>(code >> shift & 0xFFU));
        }
        message.insert(message.end(), octets.begin(), octets.end());
        if (const auto got = aiot::nas::unprotect(message, keys, way); got.has_value()) {
            (void)aiot::nas::protect(got->message, keys, false, way);
        }
    }
    return 0;
}
