## ADR-0848: SMS is charged on N46, reserved first and paid when delivered

**Date:** 2026-12-22. **Status:** Proposed.

**Context.** The CHF accepted an `sMSChargingInformation` block, but the SMSF never charged and the
CHF ignored `oneTimeEvent`. SMS is step 5 of the N1-N100 program (user, 2026-12-20), and the next
TESTMASTER run charges SMS. TS 32.274 V19.1.0 clauses 5.4, 6.2a and 6.5, TS 32.291 V19.7.0.

**Decision.**

- **SMSF, three modes** (`sms_charging.mode`), as TS 32.274 5.4.2 has them:
  - `ECUR` (default): Charging Data Request [Initial] before the SMS is accepted, [Termination] with
    the outcome. An SMS that was not delivered costs nothing.
  - `IEC`: [Event] before the SMS is accepted. It costs the same if delivery fails; clause 5.4 has no
    refund.
  - `PEC`: [Event] with the outcome. Never refused.
- **What is charged:** an SMS-SUBMIT that goes to the SMS-IWMSC and an SMS-DELIVER, each with its
  switch (`charge_mo`, `charge_mt`). An SMS-COMMAND and an SMS-STATUS-REPORT are free.
- **A refused SMS goes nowhere.** The sender gets RP-ERROR #50, the SMS-GMSC 403
  SERVICE_NOT_ALLOWED. Without a verdict (no answer, 5xx) the SMS is refused too, with RP-ERROR #38
  or 500, unless `continue_on_chf_failure` is true; then it is carried uncharged. No 3GPP text maps
  a charging outcome to an RP cause, so both causes are settings.
- **A single SMS carries no units on the wire.** TS 32.274 table 6.2a.1.2.1.1 has Multiple Unit
  Usage only for more than one SMS. The CHF adds the rating group (`sms_rating_group`, 5) and one
  unit, or none when `sMSresult` is present ("if unsuccessful"). MO and MT can still have their own
  price: `chargingScope` on `SMS.sMMessageType`.
- **One SMS costs one SMS.** A price for 100 SMS is divided; a subscriber who can pay for one SMS
  gets it through.
- **CHF, one-time events** of any service: reserved and settled in the same request, one CDR with
  operation `Event`, no resource left. IEC is answered 403 `QUOTA_LIMIT_REACHED` for an empty
  account and 500 when the balance system does not answer (ADR-0830). `oneTimeEvent` without a type
  counts as IEC, an unknown type is a 400.
- **Billing** also reads `Event` rows; before, only `Release`. The Release row of an SMS carries what
  was paid, not what was held.
- **The outcome is sent by a worker** and repeated with the same idempotency key, so the CHF does
  not charge twice and the phone does not wait.

**Not done.**

- The CHF is the configured one ("locally provisioned", 5.4.1.3), not chosen by charging
  characteristics or by the NRF.
- An outcome the CHF did not take after `report_attempts` is logged and lost with its reservation;
  so is the reservation of an [Initial] whose answer never came. The CHF has no session timeout.
- `submissionTime`, `messageSize`, `messageClass`, `sMPriority`, `roamerInOut` are not sent.
- For every other service the Release CDR still carries the reserved amount and no currency, and
  billing uses it. Found here, not changed here.
- SMS over IMS and roaming SMS charging.

**Operator screens (ADR-0847).** `sms_charging` has a full data model (mode as a choice, RP causes
1 to 127, no unknown keys) and `sms_rating_group` is named at the CHF; 30 of the 32 built points
are ready.

**Verified (2026-12-22).** `sms_charging_integration_tests` 7 of 7 with the real nrf, smsf and chf,
PostgreSQL, Valkey and Doris, and a scripted AMF, SMS centre and balance: money held and spent in
each mode. Billing every failed SMS makes the ECUR and PEC tests fail; charging the whole price
unit makes all five end-to-end tests fail. The SMS and CHF suites next to it pass. Not tested: the
real balance management, a running deployment, load.

**Rejected alternatives.**

- **IEC as default:** an SMS to a phone that is switched off would be paid, again at each retry.
- **Units and a rating group from the SMSF:** simpler for the CHF, but the table has them for more
  than one SMS only.
- **Carrying SMS when the CHF is silent, by default:** free SMS during an outage must be a choice.
