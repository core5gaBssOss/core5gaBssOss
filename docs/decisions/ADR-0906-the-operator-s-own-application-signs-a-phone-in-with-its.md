## ADR-0906: The operator's own application signs a phone in with its AKMA key (N62)

**Date:** 2026-12-26. **Status:** Accepted. Reference point N62, step 8 of the N1 to N100 program.

**Context.** The AAnF gave application keys to AFs outside the operator's network through the NEF (N63). No application inside the network
used AKMA, so N62 had one side only.

**The procedures**, TS 33.535 clause 6.2.1 (the AF gets the key from the AAnF, with the SUPI) and annex B.1.2 (the phone proves its key with
HTTP Digest in TLS), TS 33.222 clause 5.3.0, TS 24.109 annex K, `TS29535_Naanf_AKMA.yaml`.

**Decision.**

- New function `nfs/akma-af`, NF type AF at the NRF. A phone signs in with the key from its 5G registration and reads its own balance.
- It has no API of its own. The phone reads TMF654's `bucket`, and gets its own buckets and the one it shares. Of a bucket it sees the id,
  name, amounts, state and validity, not the other members.
- The AF_ID ends with the protocol identifier of TS 33.220 H.3, which has the TLS cipher suite of the phone's connection.
- Digest is SHA-256 only, `auth` or `auth-int`. A challenge is good for `nonce_seconds`, and each request counts once. The answer proves that
  the application has the key too.
- When the AAnF has no key, the answer is 403 without a realm (B.1.2.2 step 6). When the AAnF or the BSS does not answer, it is 503.
- The keys stay in memory for `context_seconds`, at most until the AAnF's expiry.
- `bss/balance-management` takes `logicalResource.id` as a filter of `bucket`, TM Forum's way of filtering, as `relatedParty.id` (ADR-0307).

**The specifications disagree on the realm.** TS 33.535 B.1.2.2 and TS 24.109 annex K b) say `3GPP-bootstrapping-akma`; annex K c) 3) says
`3gpp-akma`. `realm_prefix` chooses, and the first one is shipped.

**Verified** on 2026-12-26: `AkmaAfDigest.*`, with the SHA-256 example of RFC 7616; end to end with a real UDR, UDM, AUSF, AAnF and BSS
(`AkmaEndToEnd.APhoneReadsItsOwnBalanceWithoutAPassword`): a wrong key, an unknown A-KID and a repeated request are refused, and no other
customer's identity or bucket is in the answer.

**Not done (disclosed).**

- No phone application: the test is the phone. No phone on the market was tried.
- The application does not ask to be told when AKMA is withdrawn from a customer (TS 33.535 6.8). It can go on for `context_seconds`.
- One replica: the challenges are in memory.
- Pre-shared key TLS (B.1.3), DTLS (annex C) and OSCORE (annex D) are not built.
- The certificate is the lab CA's, which a real phone does not trust.
- Not run in Compose or in Helm.

**Rejected alternatives.** A page in the operator console: customers do not use it, and it knows no phone. The balance service with AKMA in
it: the BSS stays replaceable. An API of our own for the balance: TM Forum has one.
