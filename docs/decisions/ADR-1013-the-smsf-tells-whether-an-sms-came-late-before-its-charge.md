## ADR-1013: The SMSF tells whether an SMS came late, before its charge is closed

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** "Message on time" (12 of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)): an SMS that arrives later than promised costs nothing. Only the test told whether it was late.

**Decision:** The receiver has this product, as a company that gets alarms by SMS. The charge of the sender is closed when the service centre takes the SMS (ADR-0848), before anybody knows when it arrives. That of the receiver is closed when the phone has it.

- When the phone has acknowledged an SMS, the SMSF compares the time with TP-SCTS (TS 23.040 9.2.3.11), the moment at which the service centre took it.
- More than `mt_sms.late_after_seconds` (60) is late. The SMSF tells the CHF `late`, true or false, and then closes the charge. It waits for the CHF to take the fact, one second at most.
- The price says `chargedIf`: `late` is not true (ADR-1003).

**Limits.**

- The sender pays for an SMS that comes late. A credit for the sender is not built.
- The promise is one for the whole SMSF, not one for each customer.
- An SMS from another service centre counts by that centre's clock, and a wrong one makes it late or never late.
- If the CHF does not take the fact in time, the SMS is charged as the CHF knows it, and the log says so.
- Two SMS for one phone at the same moment, from two service centres, can swap their facts. Ours sends one after the other.
- With mode IEC the charge is made before the delivery, so the price cannot depend on it.
- Off as shipped, with `charging_facts`.

**Verified.** `SmsCharging.AnSmsThatComesLateIsFree` with real NRF, SMSF and CHF; `SmsDeliver.SaysWhenTheServiceCentreTookIt`.
