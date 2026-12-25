## ADR-0826: SMF keeps reporting usage when the CHF grants nothing

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** On the v0.3.3 main run (TESTMASTER, 2026-12-20) the CHF's databases were down from
04:57Z to 06:32Z. After they were back, 193 sessions still produced no charging records.

While its backends were down the CHF kept answering `Nchf_ConvergedCharging_Update` with 200, but
without a `grantedUnit`. The SMF took that as "no new quota to install" and returned. Our UPF
reports a threshold or quota crossing once, until the SMF sends an Update URR, so it never reported
the session again: its traffic went on and no further Update was sent. An Update that fails
outright was already handled (ADR-0668); an Update answered without a grant was not.

What the specifications say:

- TS 32.255 V19.7.0 5.2.1.8: when no quota is granted (zero units, quota limit reached, service
  rejected or denied, rating failed), a termination action applies. Where the CHF names none, it is
  the SMF's pre-configured Default Termination Action, for example "allowing packets of any
  terminated service to pass through the UPF".
- TS 29.244 V19.6.0 5.2.2.3.1: the UPF compares its counts with the thresholds and quotas the SMF
  provides.

This SMF already let the packets pass. What was missing is measuring them.

**Decision:** An Update answered without a grant re-arms the URR `no_grant_report_octets` further
on (`config/smf.json`, default 1,000,000; must be above 0). The next report's Update carries the
usage and asks for quota again. A session whose default rating group gets no grant at Create is given a URR
with the same volume; before, it got none and was never measured. An SDF flow (voice) without units
at Create keeps its gate closed, as ADR-0745 decided. So a session returns to normal by itself once the CHF grants.

- Zero granted units count as no grant. Before, a zero grant re-armed at the volume already
  reported, so every packet would have caused a report.
- The warning in the log names the `resultCode` the CHF sent, or says there was none.
- A zero grant at Create also left a voice flow's gate open; it is closed now.
- Both `usage_reporting_mode` values are covered.

The step is configuration, not a 3GPP value: smaller resumes charging sooner, larger spares the CHF.

**Not covered (disclosed).**

- **A subscriber without balance still gets service.** Pass-through stays the only default
  termination action. Dropping the packets, redirecting them and `finalUnitIndication` are not
  built. The operator's choice between them, which 5.2.1.8 asks for, needs its own change.
- A session whose Create the CHF did not answer at all has no ChargingDataRef and is not charged.
- **Money for the ungranted volume.** The CHF writes a CDR for each of these Updates, but debits at
  most what it reserved, so that volume is recorded and not debited.
- Our CHF sends no `resultCode`, so the SMF cannot tell a failed backend from an empty balance.
- A session already stuck when the SMF is upgraded is not repaired; it must be set up again.

**Rejected alternatives.**

- Re-arm at the next packet, as after a failed Update (ADR-0668): while the CHF cannot grant, every
  packet would cause a report and an Update.
- Ask again after a time instead of a volume: needs a timer per session in the SMF. An idle session
  has nothing to charge.
- Release the session: cuts off every subscriber when only the CHF's databases are down.

**Verified.** `SmfNoGrant.ASessionTheChfGrantsNothingToKeepsReportingItsUsage`: real NRF, SMF and PCF
with a scripted UPF and CHF; no grant, then a grant, then zero units with `QUOTA_LIMIT_REACHED`. It
passes and fails when the re-arm is taken out. `ASessionWithoutAGrantAtCreateIsMeasuredAndAsksAgain`
covers Create. `SmfNoGrantVoice` (2 cases) covers the closed voice gate. `SmfUsageReporting` (5 tests) covers the arithmetic in
both modes; `SmfDlDataPaging` (2 tests) and `SmfVoiceSdfFlow` pass with the scripted UPF moved to
`tests/integration/scripted_upf.hpp`. `since_last_report` was not run end to end. Not yet run on
the long-run machine.

**Update 2026-12-25 (ADR-0891).** Nothing passes without a grant any more: after a refusal the flow is blocked and the SMF asks
again. `no_grant_report_octets` is only for services that the CHF authorizes without units.
