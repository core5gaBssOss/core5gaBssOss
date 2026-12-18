## ADR-0803: Usage reports carry the usage since the last report, behind a UPF and SMF switch (ADR-0793 stage 1)

**Date:** 2026-12-14. **Status:** Accepted (ADR-0793 option B stage 1, user-chosen 2026-12-13). The switch stays at "cumulative" until ADR-0793 stage 2 (CHF settlement) lands. Depends on PR #207 (ADR-0793).

**Context.** ADR-0793 found that this project's UPF reports a URR's usage since the session started
(ADR-0071, ADR-0646), while TS 29.244 V19.6.0 clause 5.2.2.3.1 says that upon a usage report the UP
function shall "reset its ongoing measurement counts", report "the usage since the last report",
re-apply the thresholds if a threshold triggered the report (otherwise subtract the reported usage
from them), and subtract the reported usage from the quota; on a new threshold or quota it compares
its ongoing counts with the new values and discards any remaining quota. The Session Deletion
Response carries the usage since the last report (same clause). TS 32.255 V19.7.0 5.2.1.2.1 has the
SMF close the counts on each chargeable event. The user chose option B: counts since the last report,
end to end, in two stages. Stage 1 (this ADR) is the UPF and the SMF. Stage 2 is the CHF settling a
session on the sum of its intervals instead of its Release alone (ADR-0297).

**Decision:** The UPF and the SMF can report and forward each URR's usage since its last report (TS 29.244 V19.6.0 5.2.2.3.1), behind a `usage_reporting_mode` switch that defaults to today's cumulative behaviour.

1. A configuration key `usage_reporting_mode` in `config/upf.json` and `config/smf.json` (environment
   override `UPF_USAGE_REPORTING_MODE` / `SMF_USAGE_REPORTING_MODE`): `"cumulative"` (default,
   today's behaviour, unchanged) or `"since_last_report"`. Any other value stops the NF at start-up.
   **The two NFs must carry the same value, and `"since_last_report"` may only be set together with
   ADR-0793 stage 2**: until then the CHF settles on the Release's usedUnitContainer alone (ADR-0297)
   and would charge only the last interval.
2. UPF: one per-URR reporting state (`upf::usage::UrrReporting`, nfs/upf/src/usage_meter.hpp) shared
   by the session URR (`usage::Meter`) and the SDF URRs (`sdf::Classifier`, ADR-0745). In
   since-last-report mode it keeps a **user-space baseline** of the usage already reported, plus what
   remains of the threshold and the quota. A report sets the baseline to the current count (the
   "reset"), re-applies the threshold when the threshold triggered it (otherwise subtracts the reported
   usage), and subtracts the reported usage from the quota. The quota is reported (VOLQU) once until
   the CP provisions a new one. Update URR keeps the baseline, so the new values are compared with the
   counts since the last report, and replaces the remaining quota. The Session Deletion Response
   carries the count minus the baseline.
3. The **kernel counter is not reset**: the XDP program's per-TEID `total_octets` is incremented with
   `__sync_fetch_and_add` while user space reads it, and no BPF map operation reads-and-zeroes it
   atomically, so a reset would lose or double-count the octets in flight. It stays cumulative; the
   baseline lives in user space. Its one-shot threshold event fires once per re-arm, so in
   since-last-report mode the UPF also checks the URR on every uplink T-PDU sample, not only when
   user-space counts exist.
4. SMF (`nfs/smf/src/usage_reporting.hpp`): in since-last-report mode each report's volume is
   forwarded as that interval's usedUnitContainer, and the URR is re-armed relative to the reset
   count: threshold = 90% of the grant, quota = the grant (cumulative: report + 90% / report + grant,
   ADR-0050 stage 5). An interval that no CHF request carried (the Update got no answer after its
   retries, ADR-0668, or the charging queue was full) is kept per ChargingDataRef and added to the
   session's next Update, or to its Release. After a failed Update the URR is re-armed at 1 octet
   (cumulative: report + 1).
5. Nupf_EventExposure (ADR-0661, `Datapath::session_volumes`) and `sdf::Classifier::volumes` stay
   cumulative in both modes: they expose the session's usage, not the charging intervals.

**Tests.** `UpfUsageMeterSinceLastReport.*` and
`UpfSdf.SinceLastReportTheSdfUrrReportsIntervalsAndTheDeletionTheRemainder`
(upf_datapath_internal_tests): two consecutive reports carry intervals that, with the Deletion
remainder, add up to the session's usage; the quota is reduced by each report; an Update is compared
with the counts since the last report. `SmfUsageReporting.*` (smf_usage_reporting_tests): the
re-arm arithmetic in both modes and the carry-forward. Verified 2026-12-14 in a Debug build: smf_usage_reporting_tests 4/4 and
upf_datapath_internal_tests 52/52 pass. With `UrrReporting` and the SMF re-arm helpers forced onto
their cumulative path (today's behaviour), the 4 UPF since-last-report tests and
`SmfUsageReporting.SinceLastReportReArmsRelativeToTheResetCount` fail; the carry-forward and parse
tests cover new code with no old counterpart.

**Disclosed limits.**
- In since-last-report mode a quota report that also reaches the threshold re-applies the threshold
  (as ADR-0669 latches it in the cumulative mode) instead of subtracting, so the next packet does not
  produce an empty threshold report. The clause does not address both at once; this is a reading.
- The kernel's threshold events become hints in since-last-report mode; the per-sample check costs a
  map lookup and a mutex per uplink sample on sessions with a URR.
- The carry-forward is for the session URR only; an SDF URR's unsent interval is still lost when its
  Update fails (as its cumulative count is today re-armed by the next report). It is in memory: an SMF
  restart loses it.
- No N4 test over a real PFCP association: the tests drive the UPF's meter and classifier and the
  SMF's arithmetic directly. Not run end to end, and the switch has not been flipped in the lab.
- ADR-0793's own status note is left to PR #207 (the file is not on main yet); this ADR records it.

**Rejected alternatives.**
- Resetting the BPF counter (map update to 0 after a report): races the in-kernel increments, see 3.
- Rebasing the kernel's threshold to baseline + threshold after each report instead of checking
  every sample: a second BPF map write per report, and the quota/threshold logic would live in two
  places again; possible later if the per-sample cost shows up in a measurement.
- Switching unconditionally: the CHF would under-charge until stage 2.
- Re-arming at used+1 after a failed Update in since-last-report mode without a carry-forward: the
  next report would no longer contain the unsent interval, so it would never be charged.
