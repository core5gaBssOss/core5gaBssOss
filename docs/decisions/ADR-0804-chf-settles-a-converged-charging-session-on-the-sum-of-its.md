## ADR-0804: CHF settles a converged-charging session on the sum of its usage intervals, behind usage_settlement_mode (ADR-0793 option B, stage 2)

**Date:** 2026-12-14. **Status:** Accepted.

**Context.** ADR-0793 (option B, accepted) found that the UPF and the CHF disagree about what a
usage report means. TS 29.244 V19.6.0 clause 5.2.2.3.1 has the UP function reset its measurement
counts at every usage report and send the remainder since the last report in the Session
Deletion Response; TS 32.255 V19.7.0 clause 5.2.1.2.1 closes the counts and opens new ones at each
chargeable event. Each Nchf_ConvergedCharging_Update then carries one interval and the Release
carries only the last one. The CHF, since ADR-0297, settles on the Release's usedUnitContainer
figures alone, which is correct only while the UPF reports cumulative counts. Stage 1 (ADR-0803,
PR #223) put the SMF/UPF behaviour behind `usage_reporting_mode` (`cumulative`, the default, or
`since_last_report`). This is stage 2, the CHF half.

**Decision.**
- New `config/chf.json` key `usage_settlement_mode` (env `CHF_USAGE_SETTLEMENT_MODE`):
  `release_figure` (the default, the ADR-0297 behaviour unchanged) or `sum_of_intervals`. Any other
  value fails start. It flips together with the SMF/UPF switch: `cumulative` pairs with
  `release_figure`, `since_last_report` with `sum_of_intervals`. A mismatched pair undercharges
  (intervals settled on the last one) or overcharges (cumulative counts summed); the CHF cannot tell
  which the SMF sends, so the pairing is an operator rule, logged at start.
- In `sum_of_intervals` mode each Update adds the volume, service units and time of all its
  usedUnitContainers to a per-ChargingDataRef running sum, and Release adds its own and settles
  on the total (proportional_debit, unit pooling ADR-0330 and finalize ADR-0297 as before).
- The sum lives in Redis (`chf:cdr:intervals:{ref}`, one hash, single-key operations per ADR-0444),
  beside the session's reserved and granted totals, so it survives a CHF restart as they do. It is
  deleted once the Release has settled.
- A retransmission is counted once: each interval is claimed by its invocationSequenceNumber with
  HSETNX inside the same Lua script that adds the units, so a resend (the SMF resends a timed-out
  Update with the same number and retransmissionIndicator=true; v0.3.2 saw 1,526) adds nothing, and
  two copies racing cannot both count. A repeated Update also skips the QuotaFeatureStore history
  (ADR-0074), so the AI quota-sizing features are not shifted twice.
- Per-CDR `used_total_volume`, the billing line's `usedTotalVolume` (billing_items.cpp) and
  `QuotaFeatureStore::record_usage` keep reading each request's own usedUnitContainer, which in this
  mode is the interval. No change was needed there: they already record what each request carries.

**Diameter Gy and CAP (checked, not changed).**
- Gy CCR-Termination settles on the CCR-T's own Used-Service-Unit CC-Total-Octets only
  (diameter_server.cpp, ADR-0297). In this project's reading of RFC 4006 clause 8.19,
  Used-Service-Unit is measured from where the previous measurement ended, so Gy has the same
  undercharge whatever this switch says. RFC 4006 is not vendored under specs/, so this reading has
  not been checked against the text. It is left for its own decision rather than changed here.
- CAP settles on the final ApplyChargingReport's elapsed time against the session's whole granted
  time (cap_server.cpp, ADR-0298/0304); periodic reports (legActive=true) re-authorize but are not
  summed. That is correct only if the reported time runs from answer rather than from the last
  report. TS 29.078 is not vendored, so this is not checked either. Not changed.

**Rejected alternatives.**
- Keep the sum in CHF process memory: simpler, but a CHF restart mid-session would lose every
  interval before it and settle on the Release's remainder, the very undercharge this fixes.
- De-duplicate on the TS 29.500 idempotency key (IdempotencyStore) instead of the sequence number:
  the SMF's retransmission does not always carry one, and the key expires on a TTL; the
  invocationSequenceNumber is in every request and is unique per ChargingDataRef.
- Detect the reporting mode from the data (for example, a Release figure larger than the sum of
  Updates): a guess, wrong for short sessions, and it would hide a misconfigured pair instead of
  making it an operator setting.
- Settle incrementally at each Update (debit as it goes): changes the reservation model of
  ADR-0057/0297 and the ABMF ledger, far wider than this fix.

**Disclosed limits.**
- The ledger is written only in `sum_of_intervals` mode; the default costs no extra Redis traffic.
- An Update that races its own session's Release (the SMF's ChargingUpdateQueue, ADR-0668, orders
  them per session, so this should not happen) could be added after the sum was read and then
  erased: that interval would be lost from settlement. Not tested.
- A retransmission is still rated and reserved again, as before this change (the TS 29.500
  idempotency key catches the case where the SMF sends one); only the settlement and the quota
  history count it once.
- Tests are against the ledger and settlement functions with real Redis, not through a running
  CHF with the balance service; the end-to-end check is the next TESTMASTER run with both switches
  flipped.
- The ledger hash holds one `seq:<n>` field per Update and is deleted at Release. A session whose
  Release never arrives leaves its hash behind, as it already leaves `chf:cdr:content:{ref}`; there
  is no TTL, because a PDU session can legitimately last for days.

**Verified.** `tests/integration/test_chf_usage_settlement.cpp`, against a real Valkey 8:
`ParsesOnlyTheTwoModes`, `SumModeReleaseDebitsTheSumOfEveryInterval` (100,000 + 200,000 + 50,000
octets settle as 350,000, a 3.50 debit of 10.00 reserved), `ARetransmittedUpdateIsCountedOnce`,
`ReleaseFigureModeIsUnchanged` and `TheRunningSumSurvivesANewLedgerInstance`, 5/5 pass. Checked
failing on the old behaviour: with settlement forced to the Release figure (ADR-0297), the sum,
retransmission and restart tests fail (debit 0.5, not 3.5); with the HSETNX claim removed, the
retransmission and restart tests fail (debit 7.5 and 5.5, volume 800,000); with the ledger used in
`release_figure` mode, `ReleaseFigureModeIsUnchanged` fails.
