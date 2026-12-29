## ADR-0979: Ambient IoT: the ADM keeps the keys of the devices

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** Ambient IoT devices ("tags") have no battery and no SIM. The network finds them, checks that they are
genuine, and reads, writes or disables them (TS 23.369). ADR-0543 lists what is missing. The root is the ADM (TS 29.369):
it has the profile of each device and the key that only the device and the operator know.

**Decision:** A new library and a new NF.

- `libs/aiot-core` has what the AIOTF, the ADM and a device share: the identifiers of TS 23.003 V19.8.0 clause 31, the
  keys and the authentication of TS 33.369 V19.4.0 5.2.2 and 5.3.2, and the NAS messages of TS 24.369 V19.3.0.
- `nfs/adm` serves `Nadm_DM` (profiles, and what an AF may do) from the UDR, and `Nadm_Sec` (random numbers,
  authentication vectors, session keys). The root keys never leave it.
- The keys are in a file of the operator (`device_keys_file`), next to the certificate of the ADM. The specifications
  leave the place open. The lab script makes keys for four devices, which the lab's UDR knows.
- Only the AIOTF may use `Nadm_Sec`; the NEF may use `Nadm_DM`, too.

**Verified.** `adm_tests` (4) against the real NRF and ADM. The key derivation and the parsers of `aiot-core`
were run with 2,282,000 mutated inputs without a fault. The conformance tests `Aiot*` (7) pass. Not run: Compose, Helm on a cluster,
the operator screens in a browser.

**Limits.** No temporary identifiers (T-IDs): `get-tid` answers 501. TS29369_Nadm_Sec.yaml V19.2.0 has no `randN` in
its request and no way to change a T-ID; both came with V19.3.0. So a device that is named is paged by its permanent
identifier, which can be heard. TS 23.369 6.2.2 allows this where privacy is not protected. Updates of many profiles in one
request answer 501, and changes of a profile are not notified. The keys are read once, at the start.

**Rejected alternatives.** *Keys in the UDR:* its API has no field for them, and every NF that may read a profile could
then read the key. *Guessing the missing fields from TS 29.369 V19.3.0:* the YAML in hand is the source.
