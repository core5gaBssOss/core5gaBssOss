## ADR-0661: UPF USER_DATA_USAGE_MEASURES event exposure from the URR volumes, the UPF input of UE Communication analytics

**Date:** 2026-12-03. **Status:** Proposed.

**Context.** The user decided on 2026-12-03 that all 23 R19 NWDAF analytics IDs ship in v0.3.0.
UE_COMMUNICATION is the first in this track. Its procedure list was approved the same day, as
three PRs in this order: UPF (this ADR), SMF, NWDAF.

TS 23.288 V19.7.0 6.7.3.4 step 2f: "The UPF provides the requested input data to NWDAF". Table
6.7.3.2-1 lists the UPF as the source of "UE communication" (start, stop, UL/DL data rate,
traffic volume). In Nupf_EventExposure (TS29564_Nupf_EventExposure.yaml) that is the event
USER_DATA_USAGE_MEASURES. The UPF's Nupf_EventExposure (ADR-0203) stored subscriptions and never
notified, and its header said so: "no real QoS-monitoring/usage-measurement ... data production
pipeline". The data now exists: since ADR-0646 the URR counts each session's uplink and downlink
octets.

**Decision:** The UPF reports USER_DATA_USAGE_MEASURES. The pure logic is in
`nfs/upf/src/usage_exposure.{hpp,cpp}`; the routes and the reporting thread are in `main.cpp`.

1. **CreateSubscription.** A subscription whose `eventList` has USER_DATA_USAGE_MEASURES becomes a
   reporting plan. Subscriptions for other events are stored as before and never reported.
   - The session is the one whose downlink PDR carries the subscription's
     `ueIpAddress.ipv4Addr` (ADR-0645). The map is filled at the Create PDR and emptied at Session
     Deletion, with or without a datapath.
   - What this UPF cannot measure is refused rather than stored and silently never reported:
     400, cause OPTIONAL_IE_INCORRECT (TS 29.500 Table 5.2.7.2-1), with the member in
     `invalidParams`. That covers: no `ueIpAddress.ipv4Addr`, `anyUe`, a `measurementTypes`
     other than VOLUME_MEASUREMENT, a `granularityOfMeasurement` other than PER_SESSION, `appIds`
     or `trafficFilters`, the CONTINUOUS trigger, PERIODIC without a positive `repPeriod`, and an
     `expiry` that is not a UTC DateTime.
2. **`immediateFlag`.** The current measurement goes in the 201's `reportList` (CreatedEventSubscription).
3. **Reports.** A thread checks once a second and POSTs NotificationData to `eventNotifyUri` (the
   `eeNotification` callback, 204 expected).
   - ONE_TIME reports once. PERIODIC reports every `repPeriod`.
   - `maxReports` and `expiry` end the subscription, which is then removed from the store too.
   - Each NotificationItem carries:
     - `eventType`, `ueIpv4Addr`, `timeStamp` and `startTime` (when the subscription began);
     - the subscription's `supi`, `dnn` and `snssai`, if it carried them;
     - one `userDataUsageMeasurements` entry whose `volumeMeasurement` has `totalVolume`,
       `ulVolume` and `dlVolume`, as TS29571 TrafficVolume in whole octets ("1500 B").
4. **The volumes.** They are the URR's cumulative counts: the kernel's uplink octets plus the
   userspace uplink and downlink counts. `Datapath::session_volumes` reads them; it is the same
   sum Session Deletion reports, read without removing anything.
5. **NRF profile.** The UPF's NF profile now lists its services, `nupf-ee` (apiFullVersion 1.2.1)
   and `nupf-gueip` (1.1.1), each YAML's `info.version`, with an `ipEndPoints` entry for the
   advertised IPv4 and SBI port. Before this the profile had no `nfServices`, so no consumer could
   discover where Nupf_EventExposure is; the SMF part (next PR) discovers it this way.
6. **ModifySubscription.** The patched subscription is planned again: refused the same way, or
   reporting restarts from now. DeleteSubscription stops reporting.

Disclosed simplifications, stubs and non-conformance:

- **Volumes only exist for a session with a URR**, i.e. one the CHF granted a quota for (ADR-0050,
  ADR-0646). A session without a URR, a UE IP with no session, or a UPF without a datapath
  (no CAP_NET_ADMIN, as in CI) has nothing to report: the report is skipped and logged. It still
  counts towards ONE_TIME and `maxReports`. The 201 then carries no `reportList`. No zero is ever
  reported in place of a measurement.
- No packet counts, no throughput, no per-application or per-flow measurement, and no
  USER_DATA_USAGE_TRENDS.
- The session is selected by IPv4 only. The UPF is not told the SUPI over N4, so a subscription by
  SUPI alone cannot be served. That is why the SMF part (next PR) subscribes with the UE IP.
- No muting, no sampling ratio, no partitioning criteria, no bundling. No SUBSCRIPTION_TERMINATION
  report is sent when `maxReports` or `expiry` ends a subscription.
- A notification the consumer does not answer 204 is logged and not retried. A 307/308 redirect
  is not followed.
- A ONE_TIME subscription with `immediateFlag` is answered 201 with a Location, but it has already
  ended once its single report is in the `reportList`.
- Notifications carry no access token. TS 33.501 13.4.1.0 exempts notifications, as everywhere
  else in this build.
- The cause for an unsupported option is OPTIONAL_IE_INCORRECT. TS 29.500 Table 5.2.7.2-1 has no
  "not supported" cause for 400, and 501 has no cause in that table. This is this project's
  choice, not a spec-mandated one.

**Rejected alternatives.**

- *Store unsupported subscriptions and never report them,* as before. A consumer cannot tell such
  a subscription from one whose UE is simply idle. Refusing with the member named is the honest
  answer.
- *Report zeros when nothing is measured.* That would present a fabricated measurement as real.
- *Let the NWDAF subscribe to the UPF directly.* TS 23.288 6.7.3.4 step 2c has the NWDAF subscribe
  via the SMF, which knows the SUPI-to-UE-IP binding. The UPF serves any consumer; the SMF part is
  the next PR.
- *Count packets in the meter for `totalNbOfPackets`.* That would be a datapath change for an
  optional member, with no consumer in this track.

**Verified** (2026-12-03, this branch):

- `UpfUsageExposure.*` in `tests/integration/test_upf_usage_exposure.cpp` (target
  `upf_datapath_internal_tests`), 9 tests, passed locally (built standalone). They cover the
  plan, the refusals with their pointers, the NotificationData shape against the TS29564 required
  members and the TS29571 TrafficVolume pattern, DateTime, the report schedule
  (PERIODIC/maxReports, ONE_TIME, immediate, expiry) and the UE IP map.
- `UpfEventExposureIntegration.UserDataUsageMeasuresNeedsAUeIpAndReportsOnlyWhatIsMeasured` runs
  the real UPF binary. It covers the 400 with `invalidParams`, then a 201 with no `reportList`,
  then the 204 delete. It compiles (syntax-only) but has not run locally; CI is its first run.
- The changed UPF sources compile syntax-only. A notification with real volumes needs the
  datapath, i.e. CAP_NET_ADMIN, so it has not been observed. The lab run is the first place it can
  be.
