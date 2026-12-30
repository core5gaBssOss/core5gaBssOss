## ADR-0973: A drone registers at the UAE server with the key of its SIM

**Date:** 2026-12-29. **Status:** Accepted. Goes into v0.5.0.

**Context.** Most of the APIs that the UAE server still lacks (ADR-0972) end at the drone. Its link to the server,
U1-AE, is XML over HTTP (TS 24.257 V19.4.0); a drone or controller registers there first (TS 23.255 V19.5.0
7.1a.2). The server has to check who it is, but the specification leaves open how.

**Decision:** `nfs/uae` serves the registration, its update and the de-registration (TS 24.257 6.4 to 6.6), off by
default (`drone_link.enabled`).

- The drone shows itself with a key of its SIM: AKMA and TLS 1.3 with that key, as phones do at the 5G DDNMF
  (ADR-0928). There is no password and no certificate in the drone.
- The AAnF names the GPSI of the SIM. A drone registers itself only, by that GPSI or by the CAA-level ID that the
  operator has for it in `uav_ids`; for another the answer is `failure`.
- The listener for phones moved from `nfs/ddnmf` to `libs/app-keys`; both NFs use it.
- `KeySource` is told which identity it needs, SUPI (as before) or GPSI, since the AAnF gives only one of them.
- Registrations are in Valkey. `registration_max_lifetime_seconds` limits them; an update without a lifetime
  keeps the old one.

**What the specification leaves open or has wrong.** The lifetimes have no unit; they are read as seconds. The root is
`uae-info` in the schema and `UAE-info` in the text; both are read, the first is written. The schema's element for the
switching policy of C2, a mandatory one, has a space and a dash in its name (`policy-of –C2-switching`): no XML
document can have it. A C2 configuration for the drone can therefore not be written as specified; it waits for a
corrected version or a decision of the user.

**Limits.** Of TS 24.257 only the registration is there; nothing is sent to a drone yet. What a drone says it can do
(`UAS-UE-information`) is a free text, stored and not used. AKMA only, not GBA. The operator has to put the
server's name into `gpsi_af_fqdns` of the AAnF. Being authorized by the USS (ADR-0971) is not checked again here.

**Rejected alternatives.** *A certificate for each drone:* a second identity beside the SIM. *SEAL identity management
(TS 24.547):* not in the project. *A copy of the DDNMF's listener:* the same security code twice.

**Verified:** `uae_tests` 11 of 11; in `UaeServer.ADroneRegistersItselfOnly` a client with the derived key goes through
the real AAnF, NRF and UAE server: it registers, updates, outlasts a restart, de-registers, and is refused for another
drone's ID and with a wrong key. Not verified: a real drone or UE; the AAnF's key came from a stand-in for the AUSF.

**Update 2026-12-30:** ADR-0996 brings messages to the drones, and the name of the C2 policy element, `policy-of-C2-switching`.
