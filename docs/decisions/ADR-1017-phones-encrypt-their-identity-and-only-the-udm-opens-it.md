## ADR-1017: Phones encrypt their identity and only the UDM opens it

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** TS 33.501 6.12: a phone names itself with a SUCI, its SUPI encrypted for the home network. The UDM could open one (ADR-0070), but with private keys written in the source, the published ones of annex C.4. The AMF took a SUCI with the null scheme only, so a phone that encrypted its identity was refused.

**Decision:**

- The AMF takes the null scheme, profile A and profile B, for an IMSI and for a NAI, and gives each SUCI to the AUSF as it is (6.1.2). It learns the SUPI from the AUSF with the success (6.1.3.2 step 11), and refuses a success without one.
- `suci` of the UDM has the keys: ID, profile and a file. `gen-lab-pki.sh` makes one of each profile; the `.pub` files are for the SIMs. A key that cannot be read stops the start.
- `suci.accept_null_scheme` (on as shipped) says whether a phone may name itself unencrypted.
- The test phones encrypt: the last digit of the subscriber chooses profile A, B or the null scheme.

**Rejected.** The SUCI in place of the SUPI between the functions of the core: 3GPP uses the SUPI there after the login. Charging, policy and lawful interception need it, and a SUCI is another one each time.

**Limits.**

- The null scheme is accepted as shipped, because the simulated phones of the load runs use it.
- The key files are read at the start.
- A scheme of the operator's own (12 to 15) is refused.
- An AUSF that is given a SUPI by another function still takes it, as TS 29.509 allows.

**Verified.** `UdmSuci.*` with the SUCIs of annex C.4, `NasCodec.TakesAConcealedIdentity`, `NasCodec.TakesAConcealedNai`, `UdmUeidIntegration.DeconcealRealSuciWorksAndTamperedMacIs400`, and the registrations of the integration tests with a real AMF, AUSF, UDM and UDR.
