## ADR-1092: SEAL identities and keys: applications bring their users and keys

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step E of SEAL).

**Context.** Until now only the operator could say who the users of a vertical application are. And the servers of one application had no common place for the keys that protect their data. TS 29.549 V19.9.0 has 7.8.1 (`SS_IdmParameterProvisioning`) for the first and 7.6 (`SS_KMParametersProvisioning`, `SS_KeyInfoRetrieval`) for the second.

**Decision.** `nfs/seal` serves all three APIs.

- **Users** (`/ss-ipp`): an application server names the users of the services that it acts for. They come next to those of the operator, and count at once for groups, events and keys. When the operator ends the right of the server for a service, its users there are gone too.
- **Keys** (`/ss-kpp`, `/ss-kir`): an application server leaves key material for a service, a user or a phone. Each server of that service can get it, nobody else. The newest counts.
- **At rest** a key is encrypted with AES-256-GCM, as the keys of AKMA (ADR-0514), and bound to its service and user, so a moved entry does not open. The encryption key is in the file `keys_kek_file`, made by `scripts/gen-lab-pki.sh`. No log and no answer to a provisioning has a key in it.

**Rejected alternatives.**

- *Let the users of an application replace those of the operator.* Then an application could take away a phone number that the operator has checked.
- *Store keys in clear and trust the database.* TS 33.117 4.2.3.2.3 does not allow it.
- *Stop the server when the key file is missing.* All other APIs work without it. The two key APIs are then off, they are not in the NRF, and the log says so.

**Limits.**

- A user that an application brings has no phone number: `ValTargetUe` has none. Places, quality and 5G LAN groups need it, and only the operator can set it.
- The server hands out what it was given. It makes no keys itself, and the key material is not read: TS 33.434 has the contents.
- The check of "date/time in a recent window" (5.7.1.2.2) has no attribute in the YAML. The lifetime of the access token does this.
- `userUri` in the answer is the URI of the key management client that left the key. The standard calls it the URI of the user for which the response is intended, and there is no other URI.
- There is no interface to delete a key. Keys of users that no longer exist are not given out, and go when the room is needed.
- Nothing here signs a user in: the OpenID Connect part of TS 33.434 is between the SEAL client on a phone and the server, and this core has no such client.
- A new encryption key does not open the old entries. There is no change of key in steps.

**Verified.** 2027-01-02: `seal_tests`, 41 of 41 (35 of the rules, 6 with the real nrf and seal). A company brings a user, makes a group with them and leaves a key; after a restart of the server the key is still there, and when the company takes the user out, the key is not given any more. For the corrected NWDAF notification (ADR-1091): `nef_analytics_exposure_tests` (9), `nef_analytics_e2e_tests` (1), `li_nwdaf_e2e_integration_tests` (2), and `NwdafPhaseA.*`, `Mfaf*`, `Dccf*`, `Adrf.*` of `integration_tests` (21). Not tried: on the test machine.
