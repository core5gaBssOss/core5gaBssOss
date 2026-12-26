## ADR-0904: IMS calls can be charged over Nchf (N45)

**Date:** 2026-12-26. **Status:** Accepted. Reference point N45, steps 1 to 3 of the N1 to N100 program.

**Context.** The IMS-GWF charges calls over Diameter Ro (ADR-0841). TS 32.260 clause 4.4 also lets it use the CHF's service-based
interface, N45. The CHF took such requests, but no IMS node sent one.

**The procedures**, TS 32.260 clauses 5.4.1 to 5.4.3 (SCUR: Initial, Update, Termination) and table 6.4.2.2.1 (IMS Charging Information);
TS 32.291, `TS32291_Nchf_ConvergedCharging.yaml`.

**Decision.**

- Setting `charging_interface` of the IMS-GWF: `ro` (as shipped) or `nchf`, with `chf_base_url`. The call logic is the same for both: units
  before the phone rings, renewed before they run out, the call released when nothing more is granted.
- A request without an answer is repeated once with the same idempotency key, so the CHF charges it once. Then, or on a 5xx answer,
  `continue_uncharged` decides as over Ro.
- A call that gets no units is refused, and its session at the CHF is ended at once.
- The CHF settles an IMS call on the sum of its reports, whatever `usage_settlement_mode` says. That setting describes how the SMF reports.
  With the shipped `release_figure` only the last part of a call would have been paid.
- A price for calls is scoped with `chargingInformationType` = `IMS`, which holds for Ro and Nchf. One scoped with `protocol` = `Ro` does
  not match a call over Nchf.

**Verified** on 2026-12-26: `ImsGwfNchf.*` and `ImsGwf.*`; with the real CHF, catalogue and balance (`ChfImsNchfCharging.*`): a call of 240 s
and 90 s is granted 600 s and pays for 330 s, a repeated report counts once, and a customer without money gets no units.

**Not done (disclosed).**

- The CHF is a setting. It is not found at the NRF or taken from the SIP signalling, and there is no second one.
- No `notifyUri`: the CHF cannot ask for a report or end a call by itself.
- Only calls (SCUR). MESSAGE, SUBSCRIBE and other requests are not charged, as over Ro.
- User location, time zone and access network are not filled in.
- Not run with the phone simulator, in Compose or in Helm.

**Rejected alternatives.** Nchf in place of Ro: an operator with a Ro charging system needs Ro. `sum_of_intervals` as the setting for all
sessions: wrong for an SMF that reports cumulative counts.
