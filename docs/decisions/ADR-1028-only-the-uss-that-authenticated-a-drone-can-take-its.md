## ADR-1028: Only the USS that authenticated a drone can take its authorization back

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** TS 33.256 (drones) and TS 33.536 (V2X) had not been assessed. Read against V19.2.0 and V19.0.0, one "shall" of the network was missing: the NEF has to check that a USS which asks for a second authentication (5.2.1.4) or a revocation (5.2.1.5) is the one that authenticated the drone, by the identity in its certificate. The NEF relayed the request of anyone with a certificate of the operator's CA who knew the GPSI and the identity of a drone.

**Decision:** The NEF compares the DNS names in the certificate of the sender with the name of the USS of that drone: the host of its address, or the name in the new setting `uss_certificate_names`. A stranger gets 404, the same answer as for a drone that nobody knows, and the NEF logs it. `localhost` and IP addresses are no identity, so a USS whose address has only those needs the setting.

**What the two specifications want from the network, and what there is:**

| Clause | Requirement | State |
|---|---|---|
| 33.256 5.2.1.1 | UUAA only with an aerial subscription and a UAV identity | Built (ADR-0971) |
| 33.256 5.2.1.2, 5.2.1.3 | Only authorized USSs are asked | Built: those in the configuration |
| 33.256 5.2.1.4, 5.2.1.5 | The USS is the one of the drone; revocation removes the contexts | Built with this ADR; the contexts since ADR-0971 |
| 33.256 5.4.2 | C2 authorization by the USS | Built (ADR-0971) |
| 33.256 5.5 | TLS between NEF and USS | Built: mutual TLS |
| 33.256 5.3 | A USS gets the location only of drones it authorized | **Open.** Any application function with a token for monitoring events can ask |
| 33.256 5.6, 5.7 | PCF gives drones the security policy of A2X | **Open** |
| 33.256 5.10 | Change of USS | **Open** |
| 33.256 5.2.2 | The same over EPS | Not in scope: there is no EPC |
| 33.536 5.3.3.1.4.2.2 | PCF gives vehicles the security policy of PC5 | **Open:** the PCF sends the PC5 policy to the gNB only, not the V2X policy to the phone |
| 33.536 5.3 to 5.5, the rest | Keys, protection and changing identities on PC5 | For the phones, which are not ours |

**Limits.** The NEF keeps the contexts in memory: after its restart a USS gets 404 for a drone that was authenticated before, and has to wait for the next authentication.

**Rejected alternatives.** Comparing the correlation ID only: it is optional in TS 29.255, and it is no proof of who sends it.

**Verified.** 2026-12-30: `NefUavAuth.AUssIsKnownByItsCertificate`; `NefUasUuaa.*`, in which another certificate of the same CA tries to revoke, with and without the correlation ID; the drone tests of ADR-0971.
