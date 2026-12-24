// libFuzzer harness for what a phone or anybody else can send to the N3IWF and the TNGF (ADR-0887):
// IKEv2 messages and each payload that libs/ike-core reads (RFC 7296 3), EAP-5G (TS 24.502 9.3.2),
// and RADIUS from an access point (RFC 2865, 3579).
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "ike_core/eap5g.hpp"
#include "ike_core/message.hpp"
#include "non3gpp_gateway/radius.hpp"

namespace {

void read(const std::vector<ike::Payload>& payloads) {
    for (const auto& p : payloads) {
        (void)ike::parse_sa(p.body);
        (void)ike::parse_ke(p.body);
        (void)ike::parse_notify(p.body);
        (void)ike::parse_auth(p.body);
        (void)ike::parse_config(p.body);
        (void)ike::parse_traffic_selectors(p.body);
        (void)ike::parse_delete(p.body);
        if (const auto packet = ike::eap::parse(p.body)) {
            (void)ike::eap::parse_5g(*packet);
        }
    }
    (void)ike::error_in(payloads);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::uint8_t> datagram(data, size);
    ike::Message message;
    if (ike::parse(datagram, message) == ike::Parse::Ok) {
        read(message.payloads);
    }
    if (size > 0) {
        // The payloads out of an Encrypted payload.
        if (const auto inner = ike::parse_payloads(data[0], datagram.subspan(1))) {
            read(*inner);
            // What was read can be written and read again.
            const auto again = ike::encode_payloads(*inner);
            if (!inner->empty() && !ike::parse_payloads(inner->front().type, again)) {
                std::abort();
            }
        }
    }
    constexpr std::uint8_t kSecret[] = {'s', 'e', 'c', 'r', 'e', 't'};
    (void)non3gpp::radius::parse_request(datagram, kSecret);
    return 0;
}
