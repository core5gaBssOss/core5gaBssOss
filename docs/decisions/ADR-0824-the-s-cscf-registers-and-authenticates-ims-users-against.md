## ADR-0824: The S-CSCF registers and authenticates IMS users against the HSS over SBI

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** Voice over NR needs the IMS call servers. The user approved the procedures of the
P-CSCF, I-CSCF and S-CSCF on 2026-12-20. The HSS already serves the CSCFs (ADR-0819) and the SIP
layer exists (ADR-0823). Nothing can call until a user is registered, so the S-CSCF's registrar
comes first.

**Decision:** a new NF, `nfs/scscf`, increment 1: registration and authentication with IMS AKA,
re-registration, and deregistration by the user, by the HSS and by expiry (TS 24.229 5.4.1.2,
5.4.1.4, 5.4.1.5).

- `registrar.cpp` holds the TS 24.229 rules without sockets or a clock of its own.
  `hss_client.cpp` calls Nhss_imsUEAU, Nhss_imsUECM and Nhss_imsSDM (TS 29.562) instead of Cx, as
  TS 23.228 Annex AA allows. `main.cpp` joins them to SIP, the NRF and the HSS's callback.
- The authentication answer is checked here against the HSS's XRES, for `AKAv1-MD5` and
  `AKAv2-SHA-256`. One answer per challenge, within 4 minutes (reg-await-auth), under the same
  Call-ID. A UE that reports a wrong sequence number gets at most two more challenges.
- A failed or abandoned authentication is reported to the HSS (TS 29.228 6.1.2.1). Otherwise the
  HSS would show the user as "authentication pending" without end; the end-to-end test found this.
- The `integrity-protected` parameter means "the P-CSCF checked this UE". It is believed only from
  `sip_trusted_networks`; SIP from any other address is refused with 403. The Helm chart ships the
  list empty, so an installation that forgets it refuses SIP instead of trusting everyone.
- A REGISTER waits for up to three HSS calls, so it runs on a worker pool. Above
  `sip_max_pending_requests` the S-CSCF answers 503. Users are bounded by `max_registered_users`.

**Verified.** Debug build, locally; the full suite and the sanitizers are left to CI.

- `tests/integration/test_scscf_registrar.cpp`, 21 tests with a scripted HSS and clock: challenge,
  right and wrong answers, resynchronisation, expiry limits, change of contact, each kind of
  deregistration, HSS failures, malformed requests, the user limit.
- `tests/integration/test_scscf.cpp`, 9 tests with real processes. Eight run nrf, hss and scscf,
  four over UDP and the same four over TCP: a user whose USIM computes RES from K and OP registers,
  re-registers and deregisters, and the HSS's own registration status follows. The ninth checks
  that an untrusted sender is refused.

**Disclosed.**

- No calls yet: every method except REGISTER is answered 405.
- No reg event package (5.4.2.1) and no third-party REGISTER to application servers (5.4.1.7), so
  nobody is told when a registration ends.
- IMS AKA only. SIP digest, TLS, NASS and GPRS bundled authentication get 403.
- One contact per private identity and registration set; no RFC 5626 flows, no GRUU, no
  restoration procedures (TS 23.380).
- Registrations are in memory: one replica, and after a restart UEs must register again.
- The HSS address is configured, not discovered at the NRF. A profile changed at the HSS is picked
  up at the next authentication only.
- IPv4 only in `sip_trusted_networks`. Mw has no TLS or IPsec of its own (TS 33.210 is left to the
  network), so an attacker able to forge addresses inside a trusted network is not stopped.
- The CSCFs are not in the architecture map yet: its IMS area is full, and the three are added
  together when the P-CSCF and I-CSCF exist.

**Rejected alternatives.**

- *Cx over Diameter.* TS 23.228 Annex AA defines the SBI alternative, and the HSS here serves it.
- *Let the HSS verify the response.* TS 29.562 gives the S-CSCF the vector, and TS 33.203 places the
  check in the S-CSCF.
- *Trust `integrity-protected` from anyone.* It would let any host refresh or end a user's
  registration.
- *One program for all three CSCFs.* Every NF is its own binary here, and operators scale and place
  them separately.
