## ADR-0894: The AMF asks the 5G-EIR about a phone when it registers

**Date:** 2026-12-25. **Status:** Accepted. Reference point N17, step 7 of the N1 to N100 program.

**Context.** The 5G-EIR answered `GetEquipmentStatus` since ADR-0187, but no one asked it, and its three devices were in the
source code. A stolen or forbidden phone could register. The AMF did not know which phone it had in front of it at all.

**The procedure**, TS 23.502 4.2.2.2.2 steps 11 and 12, 4.7 and 5.2.4.2.2:

1. The SECURITY MODE COMMAND asks for the IMEISV (TS 24.501 8.2.25.2).
2. The phone sends it, encrypted, in the SECURITY MODE COMPLETE (8.2.26.2).
3. The AMF asks the 5G-EIR with PEI and SUPI (TS 29.511).
4. A prohibited phone gets a REGISTRATION REJECT with 5GMM cause #6 "Illegal ME" (TS 24.501 5.5.1.2.5, A.1).

**Decision.**

- AMF settings `eir_base_url` and `equipment_check`: `enabled`, `unknown_equipment` and `no_answer`. The last two are `allow` or
  `reject`: TS 29.511 5.2.2.2.2 leaves it to the AMF what follows from "not known", and no clause read here says what follows from
  silence. The default is off, so an upgrade changes nothing. A phone that was asked and gives no IMEISV counts as unknown.
- A tracked phone registers, and the AMF logs it.
- The check comes before the slice admission, so a refused phone takes no place in a slice.
- The AMF passes the PEI to the PCF and the SMF (TS 23.502 4.2.2.2.1) and keeps it with the phone's security context.
- 5G-EIR setting `equipment_lists`: `permitted`, `prohibited`, `tracked`. An entry is the beginning of an IMEI: 8 digits for a type of
  phone, 14 for one phone. The longest entry that fits decides. An entry that is there twice, or is no such number, stops the
  5G-EIR at its start. The software version and the check digit do not count, so IMEI and IMEISV of a phone give the same answer.
- Both are on the operator's screens, and generated for Compose and Helm.

**Verified** on 2026-12-25: 8 conformance tests of the coding, the answers and the lists; 5 registrations through the real NFs
(prohibited, permitted, tracked, unknown, no 5G-EIR, and switched off, where the prohibited phone still registers); and
`scripts/test/equipment-in-containers.sh`: UERANSIM's phone ends with ILLEGAL_ME while it is on the prohibited list, and
registers with data once it is off.

**Not done (disclosed).**

- Only at the initial registration. A phone that is prohibited later stays registered until it registers anew. A change of the
  lists needs a restart of the 5G-EIR.
- No emergency registration, for which operator policy may differ (4.2.2.2.2 step 12): the AMF has none.
- No Identity Request for the PEI (step 11): the security mode procedure gets it. A MAC address or EUI-64 (non-IMEISV PEI) is not read.
- The PEI is not sent to the UDM, since the AMF does not register there yet (N8), and the SMF does not put it into charging records.
- One configured 5G-EIR, no discovery at the NRF.

**Rejected alternatives.** Reject unknown phones by default: a network that switches the check on with short lists would lock out its
customers. Always ask for the IMEISV: it is needed for the check only, and a personal identifier should not be collected without
use. Lists in a database: more parts for data that changes rarely; the operator's screen already changes settings.
