## ADR-0793: UPF usage reports: cumulative counts or counts since the last report

**Date:** 2026-12-13. **Status:** Accepted, option B (maintainer, 2026-12-13). No
code changes with this ADR; the work lands as staged PRs after the running qualification run ends.

**Context.**

What the specifications say (read from the copies in `specs/3gpp/`):
- TS 29.244 V19.6.0, clause 5.2.2.3.1: "Upon generating a usage report for an URR towards the CP
  function, the UP function shall: - reset its ongoing measurement counts for the related URR (i.e.
  the UP function shall report in a usage report the network resources usage measurement since the
  last usage report for that URR)". The same clause has the UP function re-apply or adjust thresholds
  and subtract reported usage from a provisioned quota. At PFCP session termination, the Session
  Deletion Response carries "the resources that have been consumed for each URR [...] since the last
  usage report" (same clause).
- TS 32.255 V19.7.0, clause 5.2.1.2.1: on a chargeable event "the current counts are closed and sent
  [...] towards the CHF in a Charging Data Request. New counts are started by the SMF" (immediate
  report), or closed, stored and sent in the next request (deferred report). A used unit container
  therefore carries the usage of one closed count, not the session's running total.

What this project does (main, 8c6da321):
- The UPF reports cumulative URR volume since the session started, in Session Report Requests and in
  the Session Deletion Response. This is a design choice of ADR-0071 ("real cumulative usage") and is
  repeated in `nfs/upf/src/datapath.hpp`, `usage_exposure.hpp` and `main.cpp`.
- The SMF puts that cumulative figure into `usedUnitContainer.totalVolume` of every
  `Nchf_ConvergedCharging_Update` and of the Release (`perform_n40_charging_data_update`,
  `perform_n40_charging_data_release`, `nfs/smf/src/main.cpp`). Its Volume Threshold and Volume Quota
  for an Update URR are computed as absolute cumulative values (ADR-0050 stage 5).
- The CHF:
  - writes the per-Update figure to each CDR (`charging_engine.cpp`, `cdr.used_total_volume`) and to
    each billing line as `usedTotalVolume` (`billing_items.cpp`);
  - feeds it to the quota-prediction history (`quota_feature_store->record_usage`, ADR-0074);
  - settles the balance at Release from the Release's used units (ADR-0297,
    `finalize_subscriber_balance`), summing the containers of that one request.

Consequences of the current design:
- End to end it is internally consistent: the Release carries the session's final cumulative total, so
  ADR-0297 debits what was used. The v0.3.2 qualification's octets check (CDR vs UPF octets per
  session, 0.0024 %) agrees with this.
- It is not conformant on N4 (TS 29.244 5.2.2.3.1) or on N40 (TS 32.255 5.2.1.2.1).
- It would mis-charge with any conformant peer:
  - with a conformant UPF, the SMF would forward deltas, and the CHF would settle the Release on the
    last delta only, i.e. under-charge;
  - with a conformant CHF that sums containers across a session, our cumulative figures would be
    counted again and again, i.e. over-charge.
- Per-Update CDR rows and billing-line `usedTotalVolume` values are running totals, so anything that
  sums them per session over-counts. No code in this repository was found summing them across
  requests (searched `nfs/chf/src` and `bss/`). External consumers of the CDRs have not been checked.
- The quota-prediction history learns running totals, not per-interval usage (ADR-0074).
- The SMF's planned queue-full recovery (re-arming the URR when the charging queue is full; work held
  as ADR-0791) recovers a dropped report's octets only because counts are cumulative.

**Options.**

*A. Keep cumulative counts, and record them as a deliberate deviation.*
- Code: none. Document the deviation in TRACEABILITY, the UPF and SMF headers, and the compliance
  docs. State that the UPF, SMF and CHF of this project must be deployed together, and that a
  third-party UPF or CHF is not supported.
- Work: small (docs only). Risk: none to today's behaviour.
- Cost: the project stays non-conformant on N4 and N40, against its own goal of a standards-faithful,
  spec-traceable reference. Mixing with any real UPF or CHF (the swappable-BSS aim of CLAUDE.md)
  mis-charges.

*B. Move to counts since the last report, end to end (conformant).*
- UPF: reset the URR's counts on each Usage Report, and report the remainder in the Session Deletion
  Response. Re-apply and adjust thresholds and quota as clause 5.2.2.3.1 says.
- SMF: forward each report's delta in a used unit container. Compute Update URR thresholds and quota as
  values relative to the reset count, not absolute cumulative ones.
- CHF:
  - settle at Release on the session's total, i.e. the sum of the used units of every Update plus the
    Release, kept per charging data resource, instead of the Release's figure alone (ADR-0297);
  - keep the per-CDR value as the interval's usage;
  - feed the quota-prediction history the interval usage.
- Diameter Gy and CAP paths of the CHF: check that they settle the same way.
- Queue-full recovery (ADR-0791): a dropped report's delta must be kept per charging data resource and
  added to that session's next Update, not recovered by re-arming.
- Tests: N4 conformance tests for the reset and the Deletion remainder; an SMF test on threshold
  arithmetic; CHF tests that Release settlement equals the sum of the intervals; and a rerun of the
  qualification octets check with the new comparison (sum of intervals per session vs UPF total).
- Work: large; several PRs in the charging path (UPF, SMF, CHF, one at a time). Risk: billing
  correctness during the change, so merge after the running qualification run ends, and re-qualify.
- Benefit: conformant on N4 and N40; interoperable with third-party UPF/CHF; CDR rows and billing
  lines carry interval usage, which is what downstream rating and billing expect.

**Decision:** B (chosen by the maintainer 2026-12-13), staged: UPF and SMF together, then the CHF settlement, with a re-qualification
run before the next release. A remains available as an interim if the change cannot land before v0.4.0.

**Disclosed.**
- The TS 29.244 copy cited by ADR-0071 was V14.3.0; the reset rule is the same there (clause 5.2.2.3,
  "reset its ongoing measurement counts").
- Not checked: TS 32.290's general used-unit rules, the Gy (TS 32.299) path, and external CDR
  consumers. They would be checked as part of B.
- Nothing here has been measured; it is read from the specifications and the code on main.

**Rejected alternatives.**
- *Convert to deltas only in the SMF (UPF stays cumulative, SMF subtracts the previous report).* It
  would make N40 conformant but keep N4 non-conformant, and it breaks on UPF restart or report loss
  (the subtraction base is lost). It hides the deviation instead of removing it.
- *Leave it undocumented until a peer interop test.* Guardrail 3: a known non-conformance is disclosed
  first.
