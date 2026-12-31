## ADR-1063: Every application knows a phone by its own name

**Date:** 2026-12-31. **Status:** Accepted. Third part of step 5 of ADR-1032; closes the lookup that ADR-0319 left out.

**Context.** An application server sees only the IP address of a phone, but needs a name for it when it orders a location or another service of the core. TS 23.502 V19.9.0 4.15.10 gives it one: an External Identifier that is only for this application function. Our NEF answered every such request with 404, because it had no source for the phone at an address (ADR-0319). There is one now: the PCF registers every data session at the BSF, with SUPI and address.

**Decision:**

- **NEF, `POST /3gpp-ueid/v1/retrieve`** (`nfs/nef/src/ue_identity.cpp`): it asks the BSF for the session at the address and the UDM for the name of that phone for this AF. Causes as in TS 29.522 4.4.32.2: `REQUEST_NOT_AUTHORIZED`, `UE_NOT_FOUND`, `UE_ID_NOT_AVAILABLE`. **Closed by default:** `ue_identity_callers` lists who may ask. Which AF a caller may name is `application_functions`, as for the other interfaces.
- **UDM** (`nfs/udm/src/af_identifiers.cpp`): with `requested-gpsi-type=EXT_ID` it gives `extid-<name>@<realm>`. The name is the SUPI and a digest of the AF, encrypted with AES-256-SIV (RFC 5297). The same phone and AF always give the same name, two AFs get names that they cannot match, and every UDM instance can read them without a table. Settings `af_identifiers.realm` (empty: off) and `af_identifiers.key_file`; the PKI script makes the key.
- The UDM accepts such a name wherever it turns a GPSI into a SUPI.
- **EES, `Eees_UEIdentifier`** (TS 29.558 V19.8.0 5.4): `/get` and the deprecated `/fetch`, for registered servers. Not charged: TS 32.257 has no charging for it.

**Not done.**

- `get-msisdn` and `verify-msisdn` still answer 404: they need the customer's consent.
- `Nnef_UEId` `/fetch` between two NEFs still answers 204.
- A phone behind a NAT (`portNumber`) is not looked up at the UPF. DNN and slice are taken from the request, not derived from the AF.
- The EES identifies by address only, not by `ueId`, and gives no `edgeUeId`.
- A new key makes the old names unreadable; there is no change of keys with an overlap.
- An installation in Kubernetes needs the new key in the secret of the UDM: run `scripts/gen-lab-pki.sh` and `scripts/helm/lab-pki-secrets.sh` again, or add `af-identifiers.key`.

**Rejected alternatives.** *Random names in the UDR*: a table with a row for each phone and AF, written on a read. *A keyed hash*: the core could not find the phone again when the AF uses the name. *The MSISDN*: tells every application the customer's number.

**Verified:** `UdmAfIdentifiers.EachApplicationHasItsOwnNameForAPhone`; `NefUeIdentity.*` with the real NRF, UDR, UDM, BSF and NEF; `Ees.AnApplicationServerLearnsItsOwnNameForAPhone` with the real EES and a scripted NEF. Not tried with a phone in an installation.
