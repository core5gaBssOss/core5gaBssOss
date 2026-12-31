## ADR-1027: The certificates have the SBA profile of TS 33.310

**Date:** 2026-12-30. **Status:** Accepted, but for the NF instance ID.

**Context.** TS 33.501 13.1.0 wants the certificates to have the profile of TS 33.310 6.1.3c. This was never checked (finding F7 of `docs/SECURITY_COMPLIANCE.md`). Checked against V19.5.0, table 6.1.3c.3-1, the certificates of `gen-lab-pki.sh` lacked five things.

**Decision:** `gen-lab-pki.sh` makes them so now:

| Part | Before | Now |
|---|---|---|
| Subject O | the name of the lab | the home domain, `5gc.mnc070.mcc999.3gppnetwork.org` (`LAB_DOMAIN`) |
| keyUsage | digitalSignature and keyEncipherment | digitalSignature, critical |
| nfTypes (RFC 9310) | none | the type of TS 29.510, for the programs that have one |
| cRLDistributionPoint | none | `http://crl.<domain>/ca.crl` (`LAB_CRL_URI`) |
| subjectAltName | short names | critical, and with the full name `<nf>.<domain>` |

`scripts/test/certificate-profile.sh` checks new certificates in CI, or those of a folder.

An existing lab keeps its certificates until `scripts/rotate-lab-pki.sh ca` or `leaf`.

**Limits.**

- **The NF instance ID is not in subjectAltName**, though the profile says "shall" (`urn:uuid:...`). Our programs make a new ID at each start, and several copies share one certificate. Each copy needs its own certificate for that, made when it starts. An ID in the certificate that the program does not use would be wrong.
- Nobody serves the revocation list at its address in the lab. The programs read it from the file `ca/crl.pem` (ADR-0875).
- C (the country) is left out: 6.1.1 calls it optional, the table names it.
- The certificate that signs access tokens is still a bare key pair, without the profile of table 6.1.3c.3-2.
- The names for N32 between networks are in GSMA FS.34, which is not public. The SEPP has its name of TS 23.003 there.

**Rejected alternatives.** Refusing NFs without `nfTypes` at the NRF: certificates of an operator that do not have it yet would stop the network.

**Verified.** 2026-12-30: `scripts/test/certificate-profile.sh`, 9 certificates without a fault; `SeppEndToEnd.*` with such certificates.
