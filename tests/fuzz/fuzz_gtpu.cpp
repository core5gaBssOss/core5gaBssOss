// libFuzzer harness for the UPF's N3 GTP-U parser (ADR-0761, track B9): upf::uplink::parse
// (TS 29.281 5.1, 5.2.1 extension-header chain, TS 38.415 PDU Session Container), which reads every
// UDP datagram arriving on port 2152 from any gNB. Beyond memory errors (ASan/UBSan), it checks
// the invariants the datapath relies on when it slices the T-PDU out of the datagram: on Ok,
// payload_offset <= end <= datagram size. A violation aborts, which libFuzzer records as a crash.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "uplink.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::uint8_t> datagram(data, size);
    upf::uplink::Message msg;
    if (upf::uplink::parse(datagram, msg) == upf::uplink::Parse::Ok) {
        if (msg.end > size || msg.payload_offset > msg.end) {
            std::abort();
        }
    }

    // The routing step on an empty table: every outcome but Forwarded is reachable, and none may
    // read past the datagram.
    const upf::uplink::SessionTable table;
    upf::uplink::Message routed;
    (void)table.route(datagram, routed);
    return 0;
}
