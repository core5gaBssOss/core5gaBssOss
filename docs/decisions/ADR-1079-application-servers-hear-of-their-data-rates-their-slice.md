## ADR-1079: Application servers hear of their data rates, their slice and the use of an API

**Date:** 2027-01-01. **Status:** Accepted. Step 2 of the ADAES, approved by the user on 2027-01-01 (ADR-1078 is step 1). One of its four parts is left out, for want of a source of data: see "Not done".

**Context.** TS 23.436 V19.5.0 has an ADAES tell an application server how its application performs (8.2), how it performs on a slice (8.3), how service APIs are used (8.6) and how a slice is used over time (8.7). Before each was built, it was checked whether this core has real data for it.

**Decision:**

- **Use of a slice over the day** (8.7, `SS_ADAE_SliceUsagePatternAnalytics`): average and highest load, each hour of the day, and the busiest hour. The source is the slice load of the NWDAF, which comes from the counts of the NSACF. The ADAES fetches it from the NEF (`NS_LOAD_LEVEL`, TS 29.522) while a subscription is there, and keeps it by the hour (`usage_history_days`, 7).
- **Performance of an application** (8.2, `SS_ADAE_VALPerformanceAnalytics`): the average and highest data rate of named phones. The source is `DN_PERFORMANCE` of the NWDAF through the NEF, which comes from the usage reports of the UPF. The ADAES has one subscription for each phone and service, and ends it when nobody asks any more, because the NWDAF measures a phone only as long as there is one.
- **Use of a service API** (8.6, `SS_ADAE_ServiceApiAnalytics`): calls, failures, calls refused as too many, latency and versions. The source is the log of the CAPIF core function (`CAPIF_Auditing_API`), which the ADAES reads as an API management function, as 8.6.2 has it. Who called is not told.
- **The operator of CAPIF decides who may read whose log**: `log_readers` of the CAPIF core function names provider domains by their ID. It is empty at first, and then each domain reads its own calls only, as before. TS 23.436 8.6.2 step 5 has the CAPIF core function authorize the request and leaves open how.

**Own choices, because the standard is silent:**

- **A service is a data network.** `val_services` says which DNN, and which slice if any, a `valServiceId` is. All traffic of that DNN counts, so a service needs its own.
- **Phones are GPSIs.** A `valUeId` has to begin with `msisdn-` or `extid-`, because there is no other way from a VAL UE to a subscriber here. Phones have to be named, 1 to 100 of them, because the NWDAF has these statistics only of named phones. `VAL_SESSION_PERF` is about one.
- **The result for several phones** is the mean of their average rates and the highest rate of any.
- **`eventCriteria`** is a text without defined values. Here: `ALL`, `INVOCATIONS`, `FAILURES`, `THROTTLING`, `LATENCY` or `VERSIONS`.
- **`output`** is a text without a format. Here it is JSON. The performance is typed when the request has `analyticsId`, as in ADR-1078.

**Charging.** No charging specification names an ADAES. Not charged.

**Not done.**

- **Performance on a slice (8.3, `SS_ADAE_SlicePerformanceAnalytics`) is not offered.** Its typed result has only round trip time and latency. Nothing here measures either: the delays in the QoS monitoring reports of the SMF are made up for the lab (`nfs/smf/src/qos_mon_producer.hpp`). It can follow when the UPF measures delay.
- For the same reason the performance of an application has no delay, jitter or quality of experience.
- Thresholds (`repThrs`), areas, confidence, time validity, predictions and API types are refused, with their name. Retrieving slice statistics of a past time (8.7.3) is done only through `historicTimeInt`.
- The load of a slice is known from the first subscription on. Hours are UTC.

**Rejected alternatives.** *Asking the NWDAF directly*: possible for a trusted ADAES, but the NEF already turns phone numbers into subscribers and hides what an application may not know. *Giving the ADAES the key of another domain's management function*: a private key in two places. *Passing on the lab's delays*: figures that look measured and are not.

**Verified** (2027-01-01): `Adaes.AnApplicationServerHearsHowItsSliceIsUsed` and `Adaes.AnApplicationServerHearsHowFastItsPhonesAre` with the real NRF and ADAES and a scripted NEF (also after a restart, when the NEF has lost the subscription, and when nobody asks any more); `AdaesCapif.AnApiProviderHearsHowItsApiIsUsed` with the real CAPIF core function (nothing is told before `log_readers` names the ADAES; who called is not told); `AdaesUsage.*`. All of `adaes_tests` (14), `capif_integration_tests` (19) and `conformance_tests` (1006) pass. Not tried: the ADAES with the real NEF, NWDAF, NSACF and UPF together, or with a phone.
