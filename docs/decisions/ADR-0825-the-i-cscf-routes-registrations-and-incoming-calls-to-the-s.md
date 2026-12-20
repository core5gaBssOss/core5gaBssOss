## ADR-0825: The I-CSCF routes registrations and incoming calls to the S-CSCF

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** The I-CSCF is the entry of a user's home IMS. It finds the S-CSCF of a user who
registers or is called. The user approved its procedures on 2026-12-20: registration routing via the
HSS, and incoming call routing. The HSS (ADR-0819) and the S-CSCF's registrar (ADR-0824) exist.

**Decision:** a new NF, `nfs/icscf`, a transaction-stateful SIP proxy (TS 24.229 5.3.1, 5.3.2).

- `proxy.cpp` holds the TS 24.229 and RFC 3261 section 16 rules without sockets, threads or a clock
  of its own. `scscf_selector.cpp` is the S-CSCF choice of TS 29.228 6.7. `hss_client.cpp` asks the
  HSS over SBI as TS 23.228 table AA.2.2.2-1 maps it: Nhss_imsUECM_Authorize for both queries,
  Nhss_imsSDM_Get for the selection data of a reselection.
- S-CSCF names from the HSS win over capabilities. Otherwise an S-CSCF needs every mandatory
  capability, the one with the most optional ones is taken, and equal ones take turns. The S-CSCFs,
  their addresses and capabilities are configuration (`scscfs`).
- An S-CSCF that does not answer within `scscf_response_timeout_ms` (5 s) is given up and another
  one tried, marked `scscf-reselection` (TS 24.229 5.3.1.3, 5.3.2.2), until the sender's 32 s are
  over. Once a call rings, it stays where it is, for at most 185 s without news (timer C).
- A REGISTER from outside `sip_trusted_networks` gets 403. A call may come from anywhere, without
  its charging headers. The HSS is asked on worker threads; the queries waiting and the
  transactions held are both bounded, and above the bounds the answer is 503.
- The reading of public identities and the trusted-network check move from the S-CSCF into
  `libs/ims-sip`, and the endpoint there can cancel an INVITE.

**Verified.** Debug build, locally; the full suite and the sanitizers are left to CI.

- `tests/integration/test_icscf_proxy.cpp`, 20 tests with a scripted HSS, SIP sender and clock.
- `tests/integration/test_icscf.cpp`, 5 tests with real processes. Two run nrf, hss, scscf and icscf:
  a user registers and deregisters through both CSCFs, over UDP and over TCP. Three run nrf, hss and
  icscf, with the test as caller and S-CSCF: a call is answered, is cancelled, and gets 504 when the
  only S-CSCF is down.
- The S-CSCF's own 30 tests still pass after the move. The compose configuration is valid; no image
  was built and the Helm chart was not rendered.

**Disclosed.**

- A call ends at the S-CSCF for now: that one still answers 405 to everything but REGISTER.
- After a reselection the new S-CSCF does not yet tell the HSS (`scscfReselectionIndicator`), so the
  HSS refuses it for a user another S-CSCF holds. That belongs to the S-CSCF's next increment.
- Not built: originating requests from application servers ("orig", 501), public service
  identities, `pres:` and `im:` addresses (416), sending unknown numbers to the telephone network
  (404 instead), overlap signalling, session timers, Resource-Priority, SLF, emergency
  registrations as such.
- TS 29.562's Authorize has no type for a location query. One without `impi` is used, with type
  REGISTRATION. Our HSS does not evaluate services for unregistered users, so a call to one goes to
  a selected S-CSCF, which has to decide. A 403 from the HSS becomes 480.
- Stricter than TS 24.229 5.3.2.1: a request with further Route entries is relayed for trusted
  senders only, so the I-CSCF is no open relay.
- The HSS and the S-CSCFs are configured, not discovered. Transactions are in memory: one replica.
  IPv4 only in `sip_trusted_networks`; Mw has no TLS or IPsec of its own.

**Rejected alternatives.**

- *A stateless proxy.* TS 24.229 5.3.1.1 requires a stateful one for REGISTER, and trying another
  S-CSCF needs the state anyway.
- *A redirect server* (3xx with the S-CSCF's address). It shows the network's inside to callers, and
  5.3.1.2 requires forwarding.
- *Nhss_imsSDM server-name for incoming calls.* It names an assigned S-CSCF only; a user without one
  would need a second query, and TS 23.228 maps Cx-Location-Query to Authorize.
