## ADR-1042: Every parameter of a protocol can be used in a price

**Date:** 2026-12-31. **Status:** Accepted: the user made it a binding rule on 2026-12-31 ("All parameters in network protocol should be a chargeable characteristic").

**Context.** Since ADR-0303 a price applies only where its `chargingScope` fits the attributes of the request. The CHF took these from chosen places of the N40, Gy/Ro and CAP messages, so a parameter that nobody had thought of could not be used without a change of the program, and a scope could only ask for equality.

**Decision:** Whatever reaches the CHF can be used, under the name of its specification.

- **N40 (TS 32.291):** each member of the request, also of its lists, down to 16 levels, e.g. `pDUSessionChargingInformation.userInformation.roamerInOut`, and each member of the reported usage, e.g. `usedUnitContainer.0.pDUContainerInformation.qoSInformation.5qi`. The attributes that existed keep their names.
- **Gy and Ro (Diameter):** each AVP at any depth (6 levels), as text and as `.u32`, `.u64` and `.hex`: the receiver does not know the type of an AVP. Repeated AVPs also as `.0`, `.1`; the plain name is the last one, as before.
- **CAP (TS 29.078):** each parameter of the InitialDP, also those of TS 29.002 in it, by its name or, if we have none, by its tag; as a number, `.hex` or `.digits`.
- **Names with stars:** `*` is one part of a name and `**` any number: `Gy.**.Rating-Group.u32`, `triggers.*.triggerType`.
- **Tests:** a value, a list of values, and `min`, `max`, `prefix`, `exists`, `not`, which can be combined. What is missing fits only `{"exists": false}`: a price is never given because something was not sent. An object with any other member stays a plain value, as before.
- **The list for the screens** is made, not written: `gui/schema-gen/derive_charging_parameters.py` reads the YAML, the AVP dictionary and the CHF's own table (3,812 names of N40, 613 AVPs, 59 of CAP, 13 of the CHF, 25 facts). CI fails when it is out of date. A name that is not in it can be typed.

**Not done:**
- Parameters that never reach the CHF: those of NGAP, NAS, PFCP, SIP and of the SBI between other functions. Next: a setting at each function, "this operation, this member, tell the CHF as this fact about this subject" (facts: ADR-1003). Until then a price can use only the facts that are told already.
- ISUP numbers in CAP are only offered in hex. The scope of an AVP is offered in four forms because the dictionary has no types.
- `usedUnitContainer` describes what was used, and a price is chosen for what is granted next.
- `refuseIf`, `chargedIf` and `chargedWhile` depend on facts only. What is counted is the unit of the service; up and down separately, and the time of day, are not there.

**Rejected alternatives.** *A list of supported parameters in the CHF*: each new product would need a program again. *An expression language*: it is harder to check and to show on a screen, and the tests above cover the products there are.

**Verified:** `EveryParameter.*`, `ChargingCondition.*`, `ProtocolAttributes.*`, `ChargingScope.*` in `integration_tests` (38 tests). Not measured: what the larger number of attributes costs per request.
