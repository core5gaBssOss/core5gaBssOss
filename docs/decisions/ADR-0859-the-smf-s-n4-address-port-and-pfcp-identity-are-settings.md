## ADR-0859: The SMF's N4 address, port and PFCP identity are settings

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** The SMF told every UPF that its PFCP Node ID and CP F-SEID address are 127.0.0.1, and it
listened on the fixed port 8806. A UPF on another host cannot answer that address, and a UPF of another
vendor sends its own requests (Session Report) to the PFCP port 8805 (TS 29.244). It worked because our UPF
sends its reports to the address the SMF's request came from. Gap NET-02 of ADR-0860.

**Decision:** Three settings in `config/smf.json`, editable on the operator screens and listed for N4:

| Setting | Meaning | Shipped |
|---|---|---|
| `pfcp_bind_address` | where the SMF listens | `0.0.0.0` |
| `pfcp_bind_port` | its port | 8806 on one host shared with the UPF; 8805 in Compose and Helm |
| `pfcp_advertised_ipv4` | Node ID and CP F-SEID address | `auto`: the local address toward the NRF |

An address no UPF can use (not an IPv4 address, or 0.0.0.0) stops the SMF at start. A loopback address
with a UPF elsewhere is logged as an error naming the setting.

**Not done (disclosed).**

- `auto` follows the route to the NRF. Where N4 is a separate network, the address must be set.
- Our UPF still sends reports to the address and port the SMF's request came from, not to the CP F-SEID.
  An SMF of another vendor that sends from a different port would not get them.
- Node IDs are IPv4 only, no FQDN or IPv6.
- Not tested: two hosts, and a PFCP peer of another vendor. NET-02 stays open until both are done.

**Verified (2026-12-23).** `SmfN4Identity`, the real SMF at 127.0.0.2:8805 with the scripted UPF at
127.0.0.1:8805: association, session, the UPF's own report and deletion, and three unusable addresses that
stop the SMF. With the old fixed address the first test fails. All 35 `Smf*` integration tests and
`SmfPfcpSequenceWrap` (3) pass.

**Rejected alternatives.** Using `advertised_ipv4` for N4 too: SBI and N4 are often different networks. Port
8805 everywhere: on one host the UPF has it.
