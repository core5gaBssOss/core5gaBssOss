## ADR-1011: Use that looks strange stops, the customer is asked, and silence means go on

**Date:** 2026-12-30. **Status:** Accepted. Decided by the user: the customer is notified, and without a response the use resumes.

**Context.** "Strange use stops" (52 of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)) got its fact only from the test. `ABNORMAL_BEHAVIOUR` of the NWDAF (TS 23.288 6.7.5) is an estimate, so it can stop an honest customer.

**Decision:** The NWDAF informs, the CHF decides.

- **NWDAF** (`strange_use`): looks at `ABNORMAL_BEHAVIOUR` every `period_seconds` and tells the CHF `use-looks-strange` for each customer from `min_exception_level` on.
- **CHF** (`strange_use`): sets the fact `strange` for `hold_seconds` (3600). It stops only what a price refuses with `refuseIf`, so only customers who bought such a product are stopped.
- **The question.** `refuseIf` takes a `message`. When a charge is really refused, the customer gets it as an SMS, once for each stop.
- **The answer.** An SMS that begins with `1` ("it is me"): the use goes on at once. `2` ("it is not me"): it stays stopped until the customer answers `1`, 30 days at most. **No answer: it goes on by itself after `hold_seconds`.** An app of the operator can give
  the same answer with `POST /chf-admin/v1/strange-use/answers`.
- **Not again at once.** For `quiet_seconds` (a day) there is no second stop, or the same finding would hold the customer for ever.
- **SMSC** (`operator_messages`): takes a text of the operator (`POST /smsc-admin/v1/messages`) into its store, with its retries, and passes an SMS to the operator's number on to the CHF. Both are our own interfaces, not 3GPP ones.

All three are off as shipped.

**Limits.**

- A text has 160 characters of the 7 bit alphabet at most, in one language for each price.
- The CHF tries five times to give the text to the SMSC. If the customer is not reached, the use still goes on after `hold_seconds`.
- The SMSF charges these SMS like any other when it charges SMS. A price for them, or none, is up to the catalogue.
- A session that was refused is ended by the network; the phone has to begin a new one.
- Nobody tells the customer that the use goes on again; the message should say it.
- `min_exception_level` 3 of 10 is a choice, not measured with real customers.

**Rejected alternative.** To stop until the customer answers: a phone that is off, or a wrong estimate, would leave somebody without service.

**Verified.** `StrangeUse.TheCustomerIsAskedAndSilenceMeansGoOn` (real NRF and CHF): silence, "it is me", "not me". `SmscEndToEnd.ATextOfTheOperatorAndTheAnswer` (real NRF, UDR, UDM, SMSF, SMSC): the text on the phone and the answer back. `SmscText.IsPackedAndReadBack`. The finding of the NWDAF itself is not part of
these tests.
