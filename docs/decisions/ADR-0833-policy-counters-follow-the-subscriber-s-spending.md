## ADR-0833: Policy counters follow the subscriber's spending

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** N28 carried spending-limit status from the CHF to the PCF and on to the SMF (ADR-0072,
ADR-0286, ADR-0328), but only when an operator set a status by hand, and then for every subscriber at
once. TS 23.503 V19.8.0 4.3.3.3 says "the CHF shall maintain policy counter(s) to track spending for a
subscription", and TS 29.594 calls them counters "maintained per subscriber within the CHF".

**Decision:**

1. `config/chf.json` `policy_counters` (empty by default: nothing changes). Each entry has a
   `policyCounterId`, a `baseStatus`, a `period` (`month`, restarting in UTC, or `none`) and rising
   `limits`, each with a `spend` and a `status`. An unusable entry stops the CHF at start.
2. One counter per subscriber and entry, in money, in Valkey. It holds what is committed: a
   reservation adds its cost, and the end of the session takes back what was not used. 5G (N40),
   Diameter Gy and CAP charge through the same two functions, so all of them count.
3. Crossing a limit, up or down, sends the TS 29.594 `statusNotification` to that subscriber's
   subscriptions. It is sent on its own thread, up to three times, so a slow PCF does not delay
   charging. It carries the status at the time of sending.
4. The PCF applies `policy_counter_actions` to a session's first decision as well, so a subscriber who
   is already over the limit starts limited. When no action applies any more, the session gets its own
   session rules back; before, it stayed limited.
5. `DELETE /chf-admin/v1/subscribers/{supi}` (our own operator resource, not 3GPP's) ends the
   subscriber's subscriptions with `subscriptionTermination`, cause `REMOVED_SUBSCRIBER`, and deletes
   their counters. The PCF accepts it and keeps the session as it is.
6. A configured counter cannot be set by hand: the admin call answers 403. Other counters keep working
   as before.

Example, matching the action shipped in `config/pcf.json`:

```json
"policy_counters": [
  {"policyCounterId": "quota-exhausted", "baseStatus": "active", "period": "month",
   "limits": [{"spend": 40, "status": "near-limit"}, {"spend": 50, "status": "terminate"}]}
]
```

**Not covered (disclosed).**

- Counters in volume or duration. TS 23.503 allows them; ours count money, in one currency.
- At the start of a month the status changes at the subscriber's next charged request, not at
  midnight. `penPolCounterStatuses` (a status announced with its activation time) is not sent.
- The refund of a session that crosses the month is taken from the new month.
- The PCF uses spending limits for PDU sessions only. TS 23.503 6.1.1.4 also allows them for access
  and mobility policy and for UE policy.
- The PCF does not change the counters of a subscription it already has (the CHF serves the PUT).
- Giving back the rules covers `sessRules`. An action that adds PCC rules is not undone.
- The CHF does not end a subscription at its `expiry`.
- Over Diameter Sy the status is in the answer (SLA); the CHF sends no notification (SNR).
- Waiting notifications are in memory: a CHF restart loses them, and the PCF then learns the status
  at the next change. Subscriptions made before this version are not notified by spending.

**Rejected alternatives.**

- Reading the balance on each request: a top-up is not negative spending, and a shared balance is not
  one subscriber's counter.
- Counting only at the end of a session: a session can last for days.
- Sending the notification on the charging thread: a PCF that does not answer would hold up charging.

**Verified.** `PolicyCounter` (3 tests) covers limits, months and unusable configurations.
`N28SpendingCounters` runs the real NRF, CHF and PCF with a scripted UDR, BSS and SMF endpoint: three
charged units take a subscriber to `near-limit` and `terminate`, the SMF endpoint gets the 1 Kbps rule,
the next session starts with it, another subscriber is not affected, the release gives both sessions
their own rate back, and removing the subscriber ends every subscription. Not run with a real SMF and
UPF in this test, and the cost on the charging path (one Valkey write per counter and grant) is not
measured.
