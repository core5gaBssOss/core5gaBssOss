## ADR-1018: The keys of the SIMs are encrypted in the UDR's database

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** K and OPc were in the clear in the UDR (ADR-0382). Who reads that database can copy each SIM. TS 33.117 4.2.3.2.3 forbids it.

**Decision:**

- `sim_key_file` of the UDR and the UDM: `<id> <64 hex digits>` in each line. The first key encrypts, each of them opens.
- The UDR encrypts `encPermanentKey`, `encOpcKey` and `encTopcKey` with AES-256-GCM before it stores them, whatever way they came. `protectionParameterId` (TS 29.505) names the key. The SUPI and the name of the field are bound to the value, so one that is copied to another customer does not open.
- At its start the UDR encrypts what an earlier release left, and again what an older key encrypted. So a new key goes on top of the file, and the old one goes when the UDR has started once.
- Only the UDM opens them. The UDR's API gives the encrypted values.

**Rejected.** To encrypt in the provisioning: each source of customers would need the key, and customers of an earlier release would stay in the clear.

**Limits.**

- The key is a file at the UDR and the UDM, not in a security module. Who has the database and a key file has the SIM keys.
- The UDM takes values without `protectionParameterId` as clear ones, for a UDR of an earlier release.
- An earlier release cannot read the database after that; a way back needs a copy of it from before.
- The start of the UDR waits until all customers are encrypted. How long that takes for millions was not measured.
- The BSS gets K and OPc of a new SIM in the clear, over mutual TLS.

**Verified.** `SimKeys.*`, `UdrOamProvisioningIntegration.*` with `AStartEncryptsTheSimKeysOfAnEarlierRelease`.
