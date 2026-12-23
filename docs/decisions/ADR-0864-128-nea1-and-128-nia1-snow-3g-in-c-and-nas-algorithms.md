## ADR-0864: 128-NEA1 and 128-NIA1 (SNOW 3G) in C++, and NAS algorithms chosen per UE

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** TS 33.501 5.5.2 requires the AMF to support NEA0, 128-NEA1, 128-NEA2, 128-NIA1 and 128-NIA2. It had only
the AES pair, and used it without looking at what the UE supports, so a UE without AES could not register. ADR-0479
kept SNOW 3G out of the repository. On 2026-12-23 the user asked for it: "Implement Snow 3G framework in C++ in our
project. Refer free5gc if you want". Gap SEC-01 of ADR-0860.

**Decision:**

1. `libs/aka-crypto` has SNOW 3G (`snow3g.{hpp,cpp}`), 128-NEA1 and 128-NIA1 with the inputs of TS 33.401 B.1.2 and
   B.2.2, and NEA0. The cipher follows free5GC's `nas` module (Apache-2.0, credited in `NOTICE`), rewritten in C++ with
   tables computed at compile time. This replaces the part of ADR-0479 that kept the algorithm out of the tree; the
   SAGE documents themselves still stay out (`scripts/check_no_restricted.py` is unchanged).
2. A NAS key carries the identity of the algorithm it was derived for (TS 33.501 A.8), and `nas_cipher`/`nas_mac` run
   that one. An algorithm that is not built throws; there is no fallback.
3. At initial registration the AMF takes the first algorithm of the operator's ordered lists that the UE supports
   (TS 33.501 6.7.1.1, the selection of ADR-0480), for ciphering and integrity separately. The choice is stored with
   the UE's security context and used after a reconnect or handover, whatever the lists say by then. Contexts stored
   by an older AMF have no choice in them and are read as 128-NEA2/128-NIA2, which is what they used.
4. No common algorithm: REGISTRATION REJECT (TS 24.501 5.5.1.2.8). The clause names no cause; the AMF sends #111.
5. Settings `nas_security.ciphering_priority` and `integrity_priority` in `config/amf.json`, on the operator screen of
   N1. Default: AES first, then SNOW 3G, so a UE that has both sees no change. NEA0 is used only if the operator lists
   it. NIA0 cannot be listed. With an empty list or an unknown name the AMF does not start.

**Licence, for the user and every operator to settle.** free5GC's Apache-2.0 licence covers its code. For the algorithm
itself, the ETSI algorithms page asks its users for a signed Restricted Usage Undertaking and an administrative fee,
through the GSMA. This project has not signed one, and nothing here says that it is not needed.

**Not done (disclosed).**

- ZUC (NEA3/NIA3, optional), and NIA0 for unauthenticated emergency sessions.
- The look-ups are in tables indexed by secret state, so an attacker who can measure this process's cache is not
  defended against. Table-based SNOW 3G has this in common.
- A provider library (ADR-0479) is still loaded and checked but not used for NAS.
- An AMF change with a different algorithm (TS 33.501 6.9.2.3.3): the AMF does not hand UEs to another AMF.
- As for its other rejections, the AMF does not release the N2 connection after the reject.

**Verified (2026-12-23).**

- `Nia1`: all seven test sets of TS 33.401 C.4, which TS 33.501 D.4.3 says apply unchanged. `Nea1` and `Snow3g`: the six
  UEA2 sets and four keystream sets in free5GC's tests; TS 35.217 holds the originals and 3GPP does not print them.
- `AmfNasAlgorithms` (3) with the real NFs: a UE with only NEA1/NIA1 registers, sets up a session, comes back with a
  ciphered container and deregisters; a UE with only NEA1 and NIA2 gets that pair; UEs with only null algorithms, only
  ZUC, no usable integrity or nothing are rejected, and the next UE registers.
- UERANSIM v3.4.0, which has its own SNOW 3G, with IA1 and EA1 only: "Selected integrity[1] ciphering[1]", registered, two
  PDU sessions established. Run by hand, not in CI. No user data: its TUN device needs root.
- The other AMF, SMS and interception tests pass with the default lists (76 passed; the one that needs its own
  PostgreSQL and Valkey was skipped).
- Not run: a handover of a SNOW 3G UE (same key derivation from the stored choice), and a commercial phone.

**Rejected alternatives.** Copying Open5GS's implementation: AGPL. Only the provider library of ADR-0479: every
operator would need the package before a mandatory algorithm works. SNOW 3G first by default: AES is faster with
hardware support and needs no undertaking.
