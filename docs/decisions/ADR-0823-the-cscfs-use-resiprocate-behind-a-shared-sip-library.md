## ADR-0823: The CSCFs use reSIProcate behind a shared SIP library

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** Voice over NR needs the P-CSCF, I-CSCF and S-CSCF (TS 23.228, TS 24.229). ADR-0545 had
left all SIP signalling out; the user put our own CSCFs in scope on 2026-12-19, and approved their
procedures and a trial of reSIProcate on 2026-12-20. Every CSCF needs the same base: SIP parsing,
the RFC 3261 transaction layer, UDP and TCP transports, and digest authentication with IMS AKA.

**Decision:** the CSCFs build on reSIProcate, through one library of ours, `libs/ims-sip`.

- `overlay-ports/resiprocate` packages upstream commit `733e9b47` (2026-12-18) for vcpkg: only its
  `rutil`, `resip` and `dum` libraries, static, with OpenSSL as the one dependency. The licence is
  Vovida 1.0, equivalent to BSD-3-Clause plus a clause on the name "VOCAL" (upstream `LICENSE.md`).
- `ims_sip::Endpoint` is one SIP listening point on UDP and TCP. The stack has its own thread and a
  second thread runs our handler, behind a bounded queue.
- `ims_sip` digest AKA covers what reSIProcate lacks: `AKAv1-MD5` (RFC 3310) and `AKAv2-SHA-256`
  (RFC 4169), the two algorithms TS 24.229 5.4.1.2.1A names, with the AKA nonce and AUTS.
- `ims_sip` reads and writes the ICID of `P-Charging-Vector` (RFC 7315), which reSIProcate stores
  as the header's value and does not find as a parameter.

Two patches are applied to upstream. One removes an `add_library` override that recurses without end
under vcpkg. The other fixes an upstream defect: `TuSelector` never stored the congestion manager,
so the stack never refused requests for an application that had fallen behind.

**Verified.** `tests/conformance/test_ims_sip.cpp`, 13 tests, passes as a Debug build, with ASan and
UBSan, and with TSan (our code only: reSIProcate itself is not built with the sanitizers):

- Digest responses equal values computed separately with Python's `hashlib` and `hmac`.
- A REGISTER with the IMS headers and its 401 challenge cross real UDP and TCP sockets on loopback.
- An unreachable next hop gives a 503, an address in use fails at start, and malformed datagrams do
  not stop the endpoint.
- With a blocked handler and a limit of 20 messages, the stack answers 503 with Retry-After. This
  test failed before the congestion patch.

**Disclosed.**

- No network function uses the library yet; the CSCFs follow in their own changes.
- No SIP over TLS, no IPsec security associations to the UE (TS 33.203), no SigComp, no `auth-int`.
- reSIProcate's own log is limited to errors, because it prints whole messages below that level.
- The upstream fix has not been reported to the reSIProcate project.
- Every checkout needs the new package. A build tree that skips the vcpkg manifest install stops at
  configure time until it is installed.

**Rejected alternatives.**

- *Sofia-SIP.* LGPL C library with its own event loop and memory pools; it fits the RAII rule badly.
- *PJSIP.* GPL or a commercial licence.
- *Kamailio or OpenSIPS as the CSCFs.* They are GPL servers with their own configuration language,
  not a library; the user asked for our own CSCFs.
- *Writing a SIP stack.* Parsing and the transaction state machines are large, security-critical and
  already solved.
- *Each CSCF using reSIProcate directly.* The digest, the charging header and the threading would be
  written three times.
