## ADR-0806: UPF measures duration and the SMF reports usedUnitContainer.time, so per-minute voice bundles are charged

**Date:** 2026-12-18; updated 2026-12-21. **Status:** Proposed. User-approved scope 2026-12-14 ("voice bundles also required", option b); step 3 of the voice program (user-approved 2026-12-20). First written as PR #232 on top of #223 (ADR-0803, since merged); rebuilt on main on 2026-12-21 as the branch feat/voice-duration, which replaces #232. Targets the next release run, not the v0.3.3 TESTMASTER run (8c6da321).

**Context.** A ProductPrice with `unitOfMeasure` in seconds/minutes already makes the CHF grant `GrantedUnit.time` and debit `UsedUnitContainer.time` (charging_engine.cpp, ADR-0304; Release in nfs/chf/src/main.cpp). But the SMF never asked the UPF to measure time and never sent `usedUnitContainer.time`, and the UPF metered volume only, so a per-minute voice bundle was never drawn down.

**Decision.**
1. pfcp-core: IE types Time Threshold 32 (TS 29.244 V19.6.0 8.2.14), Inactivity Detection Time 36 (8.2.18), Duration Measurement 67 (8.2.45), Time Quota 74 (8.2.51), all Unsigned32 seconds. Measurement Method DURAT (8.2.40 bit 1), Reporting Triggers TIMTH/TIMQU (8.2.19) and Usage Report Trigger TIMTH/TIMQU (8.2.41) as flag codecs.
2. UPF: a URR whose Measurement Method has DURAT measures duration per 5.2.2.2.1: metering starts at the first packet; with an Inactivity Detection Time (IDT) it is suspended after IDT seconds without packets and resumed by the next one; with none it is continuous. Applies to the session URR and SDF URRs (the IMS voice rating group). Time Threshold/Quota give TIMTH/TIMQU usage reports carrying Duration Measurement next to Volume Measurement; the Session Deletion Response carries it too. A ≤1 s tick on the datapath poll thread finds time crossings while no packet arrives. Honours `usage_reporting_mode` (cumulative / since last report, ADR-0803).
3. SMF: a rating group whose CHF grant carries `grantedUnit.time` gets a URR with Measurement Method DURAT|VOLUM, Time Threshold at 90% of the grant (as for volume), Time Quota at the grant and the configured IDT. Updates and the Release carry `usedUnitContainer.time` from the Duration Measurement; a time grant in the Update answer re-arms Time Threshold/Quota like volume. The volume-only URR is byte-identical to before.
4. Config: `usage_inactivity_detection_time_s` in config/smf.json, default 2, 0 to 86400; 0 sends no IDT. Nchf has no quota consumption time, so the IDT comes from configuration (TS 29.244 5.2.2.2.1 NOTE 2 allows setting it to the QCT).

5. With main of 2026-12-21 (ADR-0826, ADR-0830, ADR-0837):
   - A call's flow now ends before its PDU session (ADR-0837). The UPF puts the removed URR's Duration Measurement in the Usage Report of the Session Modification Response (TS 29.244 Table 7.5.5.2-1), and the SMF sends it as `usedUnitContainer.time` in the Update for the ended flow and, in cumulative mode, again in the Release. Without this the last part of every call -- for most calls all of it -- was never charged.
   - The SMF reads the Duration Measurement in the one reader both N4 responses use (`final_usages_from`), not in a second copy.
   - An Update answered with neither octets nor seconds is "nothing granted" (ADR-0826). A URR that measures duration is then re-armed on time too, `no_grant_report_seconds` later (config/smf.json, default 60, above 0); a time-only URR gets no volume limits. Zero seconds granted count as nothing, as zero octets do (TS 32.255 5.2.1.8).

**Disclosed simplifications / non-conformance.**
- A silence longer than the IDT counts as IDT seconds (each packet keeps the meter running for the IDT after it; the reading of Figure 5.2.2.2-1, not stated in the text).
- Seconds are whole: floor(total ms / 1000); since-last-report deltas are taken on floored totals.
- Time crossings in silence are reported up to about 1 s late (tick period).
- TIMQU is reported, forwarding is not stopped (as for VOLQU today).
- Not implemented: Immediate Start Time Metering (5.2.2.2.1), Subsequent Time Threshold/Quota, Time Quota Mechanism, Quota Holding Time.
- A time grant only arrives for rating groups granted at PDU Session Create; a voice flow added later by PDU Session Modification (ADR-0750) gets a URR only if its rating group was granted at Create.
- `no_quota_action` "drop" (ADR-0830): the retry that reopens a blocked flow re-arms volume only; a time grant on that retry is not installed, so a reopened voice flow is metered on volume until its next report. Only with "drop" (default "allow").
- Since-last-report mode: when the Update for an ended flow gets no answer, its octets are carried to the Release (ADR-0837) but its seconds are not; cumulative mode (the default) keeps both in the Release.
- `no_grant_report_seconds` is a configuration value, not a 3GPP one.
- CHF: proportional_debit sums octets and seconds into one granted weight, so a session with both a volume and a time grant debits on the mixed sum. Not changed here; reported for the CHF follow-up (#225).

**Rejected alternatives.**
- Measure time in the SMF from report timestamps: not what TS 29.244 assigns to the UP function, and blind to inactivity.
- Quota consumption time in Nchf: the TS 32.291 schema has none; inventing a field is forbidden.
- Stop forwarding on TIMQU now: volume quota does not either; both belong to the same later change.
- Base on main instead of #223: both rewrite the same meter and re-arm code, so stacking avoids a second rewrite.

**Verified (2026-12-18, measured on mastermindAI, Debug build of this branch).** Targeted runs only; the full ctest suite and the sanitizers were not run locally (CI runs them).
- `conformance_tests --gtest_filter='Pfcp*:SmfPccFlows*'`: 74 passed, including the new PfcpTimeMeasurement.IeTypesAreTheClause8Values, .MeasurementMethodBits, .ReportingAndUsageReportTriggerBits, .SecondsAreUnsigned32 and SmfPccFlows.ATimeGrantGivesTheFlowADurationMeasuringUrr, .AVolumeOnlyUrrIsUnchanged, .NoInactivityDetectionTimeWhenConfiguredZero.
- `smf_usage_reporting_tests`: 6 passed, including SmfUsageReporting.TimeRearmAfterGrant and .CarryForwardKeepsSecondsApartFromOctets.
- `upf_datapath_internal_tests --gtest_filter='UpfDurationMeter*:UpfSdf*:UpfUsageMeter*'`: 29 passed, including the six UpfDurationMeter tests, UpfSdf.ATimeOnlyCreateUrrParses and UpfSdf.VoiceMediaDrawsDownATimeQuota.
- Mutation checks (each applied alone, rebuilt, reverted): the meter ignoring the IDT fails UpfDurationMeter.AnInactivityDetectionTimeSuspendsTheMeasurement and .MeterTimeCrossingWithoutAPacketAndFinalDuration; dropping the time before a suspension fails .AnInactivityDetectionTimeSuspendsTheMeasurement; never setting TIMTH fails .CumulativeTimeThresholdThenTimeQuota.

**Verified (2026-12-21, measured on mastermindAI, Debug build of feat/voice-duration on main 8c8b1641+da348a4a).** Targeted runs only; full ctest and sanitizers run in CI.
- `conformance_tests --gtest_filter='Pfcp*:SmfPccFlows*:PcfMediaPolicy.*'`: 83 passed.
- `upf_datapath_internal_tests --gtest_filter='UpfDurationMeter*:UpfSdf*:UpfUsageMeter*'`: 32 passed, including the new UpfSdf.ARemovedVoiceFlowReportsItsSeconds.
- `smf_usage_reporting_tests`: 7 passed; SmfUsageReporting.TimeRearmAfterGrant now covers rearm_time_without_grant.
- `integration_tests --gtest_filter='SmfVoiceSdfFlow.*:SmfNoQuota*:SmfUsage*'`: 2 passed. SmfVoiceSdfFlow.ARemovedPccRuleTakesItsFlowOffTheUpfTheUeAndTheAnAndIsCharged now checks the ended call's seconds in the Update and the Release.
- Mutation checks: not keeping the removed URR's seconds in the UPF fails UpfSdf.ARemovedVoiceFlowReportsItsSeconds; not reading the Duration Measurement in the SMF fails SmfVoiceSdfFlow.ARemovedPccRule... ("a per-minute call is charged up to its end").

**Not covered by an automated test (disclosed).** The SMF wiring in nfs/smf/src/main.cpp -- reading the Duration Measurement from a PFCP usage report and putting it in `usedUnitContainer.time` of the Nchf Update and Release -- had no test: removing the assignment (mutation M4) failed nothing. Since 2026-12-21 the ended-flow path (Modification Response -> Update and Release) is tested end to end with a spawned SMF; the threshold and quota reports of a running call (Session Report -> Update) still are not. It is checked by build only, and is first exercised end to end by the next qualification run. A spawned-SMF test with a PFCP peer double is a follow-up.
