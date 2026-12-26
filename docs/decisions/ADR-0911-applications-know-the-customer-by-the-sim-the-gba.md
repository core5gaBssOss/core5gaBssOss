## ADR-0911: Applications know the customer by the SIM: the GBA bootstrapping function (N65 to N68)

**Date:** 2026-12-26. **Status:** Accepted. Reference points N65, N66, N67 and N68, step 8 of the N1 to N100 program.

**Context.** AKMA (ADR-0906) signs a customer in after a 5G registration. A phone on Wi-Fi or in a 4G network has no such registration. GBA
does the same with the SIM alone. We had one piece of it: the UDM's vector for GBA, which nobody asked for.

**The procedures**, TS 33.220 clauses 4.5.2, 4.5.3, 5.3.2 and annexes B and H; TS 33.223 clause 5.1; TS 33.222 clause 5.3; TS 24.109 clauses
4 and 5; TS 29.309 clause 5; TS 29.562 clause 6; TS 29.503 (`TS29309_Nbsp_GBA.yaml`, `TS29562_Nhss_gbaUEAU.yaml`,
`TS29562_Nhss_gbaSDM.yaml`, `TS29503_Nudm_UEAU.yaml`).

**Decision.**

- New function `nfs/gba-bsf`, NF type GBA_BSF. It is not `nfs/bsf`, the Binding Support Function of TS 29.521.
- Ub, the interface for the phones, is HTTP/1.1 on a port of its own, as TS 24.109 has it: Digest AKAv1-MD5 with `auth-int`. A challenge
  counts once. While one is open, the same phone gets the same one again: a request by someone else then costs the network no vector and
  does not make the challenge of the phone invalid. After `max_failures` wrong answers in a row the answer is 403.
- Vectors and user security settings (GUSS) come from the HSS (N65). When the HSS does not know the subscriber, or there is none, the vector
  comes from the UDM (N68).
- An application (NAF) is known by its certificate. `nafs` says for which names it may ask, which settings it may see, and whether it may
  learn the private identity or push. One that is not in the list gets 403.
- Keys for the phone (GBA_ME) and for the UICC (GBA_U), and the temporary identity (TMPI), so that the IMSI does not cross the network in
  clear at the next bootstrapping.
- The self-care site `nfs/akma-af` is the application. It offers GBA to a phone that says `3gpp-gba`, otherwise AKMA as before, and asks a
  phone to bootstrap again when the BSF does not know its key any more.
- The site is the Push-NAF too (N67): a messaging system in `push_callers` gets the push information for a phone, on a port of its own with
  mutual TLS, since phones have no certificate. How it reaches the phone is that system's part. TS 24.109 annex J sends it by WAP Push, but
  the code of its content type is still "to be added" there, and we do not invent one.
- The UDM passes the resynchronisation of a SIM on for GBA too. It ignored it before, so that such a SIM would never have come in.
- HTTP Digest and the IMPI made from an IMSI are in `libs/sbi-core` now, for the application and the BSF.

**Verified** on 2026-12-26.

- `GbaKeys.*`, `GbaBootstrapping.*`, `GbaNaf.*` and `GbaUb.*` (15 tests): keys against values computed apart from this code with Python and
  OpenSSL; the Ub exchange; TMPI; repeated, wrong and late answers; what an application may see.
- `Gba.*` (4), with a real NRF, UDR, UDM, HSS, BSF, self-care site and BSS, the test being the phone: sign-in with the SIM through the HSS
  and through the UDM, with only the customer's own balance in the answer; a SIM out of step; pushed keys; what gets no key: no token, an
  unknown certificate, an unknown subscriber, a wrong password.

**Not done (disclosed).**

- No phone on the market was tried. Their GBA clients are in the operating system and need the operator's names in the DNS.
- Not built: GBA_Digest (501) and 2G GBA; Diameter Zh and Zn for older HSSs and NAFs.
- The keys are in the memory of one BSF. After a restart the phones bootstrap again; two BSFs would not know each other's keys.
- GBA_U hides the vector with SHA-1 only; the API has no sign for a UICC that uses SHA-256.
- Over N68 there are no user security settings: the UDM has no service for them.
- The HSS takes subscriptions to changed settings but never notifies, since its data does not change while it runs. The BSF does not
  subscribe.
- An application cannot come through an SCP, because its certificate would be the SCP's.
- The errors 403 and 404 of the BSF have no `cause`: the table for them in TS 29.309 (6.1.7.3-1) is empty.
- 404 for an unknown TMPI is our choice; TS 24.109 names no status.
- Pushed keys are for TLS_AES_256_GCM_SHA384, the first choice of our site, since the connection does not exist yet when the key is made. A
  phone that connects with another suite is refused.
- Not run in Compose or in Helm.

**Rejected alternatives.** GBA in the AAnF: other keys, other interfaces, and it would hold the long-lived keys of both. Keys in Valkey:
they would open every application of the customer to whoever reads the store; a new bootstrapping costs the phone a second. TLS on Ub:
phones expect what TS 24.109 says.
