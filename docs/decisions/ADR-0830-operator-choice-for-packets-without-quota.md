## ADR-0830: Operator choice for packets without quota

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** A subscriber without balance kept getting service: the SMF always let the packets pass
(ADR-0826, not covered there). TS 32.255 V19.7.0 5.2.1.8 says a Default Termination Action "shall be
pre-configured in the SMF according to operator's policy", with passing and dropping the packets
among the defined actions. Our CHF also gave no reason for an answer without units.

**Decision:**

1. `config/smf.json` `no_quota_action`: `allow` (default, as before) or `drop`.
2. With `drop`, an answer without units closes both gates of the flow's QER (TS 29.244 8.2.7), at
   Create and at any later Update. The UPF needs no change.
3. A blocked flow sends no usage reports, so the SMF asks the CHF again by itself every
   `no_quota_retry_seconds` (default 60), with a `requestedUnit` and no usage. A grant opens the gates.
4. `resultCode` `QUOTA_MANAGEMENT_NOT_APPLICABLE` and `QUOTA_MANAGEMENT` authorize the service without
   units (TS 32.291), so they do not block.
5. The CHF answers `QUOTA_LIMIT_REACHED` when balance-management refuses the reservation. When
   balance-management does not answer, or nothing can be rated, it sends no `resultCode`, as before.

A voice flow without units at Create stays closed under both settings (ADR-0745).

**Not covered (disclosed).**

- **`drop` also blocks when the CHF's own balance or rating system is down**, until it is back and
  the next request is granted. 5.2.1.8 lists no exception for that. A CHF that does not answer at
  all does not block (ADR-0668).
- Blocking the default flow blocks the whole PDU session, a voice flow with its own quota included.
  There is no exception for emergency sessions.
- A top-up takes effect at the next request, up to `no_quota_retry_seconds` later. The CHF does not
  notify the SMF.
- Between the quota running out and the CHF's refusal the packets still pass: the UPF reports a used
  quota but does not stop by itself.
- Each request without units writes a CDR with no usage.
- The blocked flows are kept in the SMF process. After an SMF restart a blocked session stays blocked
  until it is set up again.
- Redirection and `finalUnitIndication` are not built. Our CHF grants a full quota or nothing, so it
  has no final units to announce.

**Rejected alternatives.**

- `drop` as the default: changes the service of every existing deployment.
- Blocking only on `QUOTA_LIMIT_REACHED`: 5.2.1.8 names five more cases, zero units among them.
- Releasing the session: the phone would set it up again at once.

**Verified.** Real NRF, SMF and PCF, scripted UPF and CHF: `SmfNoQuotaDrop` (3 tests): a refused
session is blocked, asks by itself and passes again after a grant; a session refused at Create starts
blocked; a service authorized without units is not blocked. The two blocking tests fail when the
setting is ignored. `ChfNoBalance` (real NRF and CHF, scripted BSS): only an empty account gives
`QUOTA_LIMIT_REACHED`. The other no-grant tests pass. Not run with real traffic through a real UPF.

**Update 2026-12-25 (ADR-0891).** `no_quota_action` is gone: packets without quota are always dropped. The UPF stops by itself
when a quota is used up, and a CHF that does not answer gives no quota either.
