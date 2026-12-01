## ADR-0651: AMF Namf_EventExposure_Notify: registration, deregistration and location reports delivered to subscribers (NWDAF UE mobility input)

**Date:** 2026-12-01. **Status:** Proposed.

**Context.** NWDAF analytics coverage is the v0.3.0 headline (ADR-0572; the NWDAF serves 4 of the 23
R19 analytics IDs once ADR-0649 merges). UE_MOBILITY (TS 23.288 V19.7.0 6.7.2) and UE_COMMUNICATION
need AMF data. Table 6.7.2.2-1 lists the AMF's inputs: the SUPI, and the TA or cells the UE enters
with a timestamp. The NWDAF collects them through Namf_EventExposure, directly or through the DCCF.
The DCCF already subscribes to the AMF (`nfs/dccf/src/main.cpp`, source kind `AMF`). The AMF serves
all six Namf_EventExposure operations (ADR-0199), but it only stored the subscriptions. It never sent
Namf_EventExposure_Notify. `nfs/amf/src/subscriptions.hpp` disclosed this: "nothing notifies them",
because there was no trigger path. NGAP registration, deregistration, PathSwitchRequest and
HandoverNotify now run end to end against the test gNB (ADR-0393, ADR-0440), and the LI POI already
hooks those four points. The user approved this as the next NWDAF step on 2026-12-01, with this
procedure list:

- TS 23.502 V19.9.0 4.15.4.2 (exposure of mobility events from the AMF), 5.2.2.3.2 (Subscribe,
  already served) and 5.2.2.3.4 (Notify).
- TS 29.518 V19.8.0 5.3.2.4.1 (Notify: POST to the notification URI, 204 expected; 404, or 400 with
  RESOURCE_CONTEXT_NOT_FOUND, ends the subscription). Data types are from 6.2.6.2.2-6.2.6.2.8, and
  the body is `AmfEventNotification` (TS29518_Namf_EventExposure.yaml callback `onEventReport`).

**Decision:**

- A new `amf::EventExposureNotifier` (`nfs/amf/src/event_exposure.{hpp,cpp}`) delivers to both stores
  (`/subscriptions` and `/set-subscriptions`). It runs on one worker thread with a bounded queue of
  1024 events. A full queue drops the event with a warning, so an NGAP procedure never waits on a
  consumer (REVIEW-5ae0ef1 SUS-02). The bound is a compile-time resource limit, not operator policy.
- Events are taken at the NGAP points that already host the LI hooks:
  - REGISTRATION ACCEPT sent → `REGISTRATION_STATE_REPORT` (`rmInfoList` [{REGISTERED,
    3GPP_ACCESS}]) and `LOCATION_REPORT`. The location is the UplinkNASTransport's
    UserLocationInformation.
  - UE-originated deregistration → `REGISTRATION_STATE_REPORT` (DEREGISTERED).
  - PathSwitchRequest acknowledged, and HandoverNotify → `LOCATION_REPORT` (the target cell).
- The location is a TS 29.571 `UserLocation.nrLocation`. Its `tai` and `ncgi` are converted from the
  UserLocationInformation the LI code already decodes (`li_location.hpp`): the TAC in hex, and the
  36-bit NR cell id as 9 hex digits.
- Report fields follow TS 29.518 Table 6.2.6.2.5-1:
  - `type`, `state`, `timeStamp` (UTC) and `supi` are always set.
  - `anyUe: true` is set only for an anyUE subscription.
  - `subscriptionId` is not set; it is only for the AMF-change notifications.
  - The notification carries the subscription's `notifyCorrelationId` and the AMF's `amfId`.
- Subscriptions are handled per TS 29.518 6.2.6.2.2, 6.2.6.2.6 and 6.2.6.2.7:
  - **Target:** `anyUE` (with `excludeSupiList`), `supi` or `includeSupiList`.
  - **Trigger:** if `options` is absent the trigger is ONE_TIME. A ONE_TIME subscription gets one
    notification and is then removed. CONTINUOUS reports every event and counts `maxReports` down.
    The AmfEventMode value takes precedence over AmfEvent (NOTE 2 of Table 6.2.6.2.3-1).
  - **State:** `state.remainReports` is set. `state.active` is false on the last report, after which
    the subscription is removed. An `expiry` in the past also removes it.
- No access token is sent with a notification (TS 33.501 13.4.1.0).

**Verification.**

- `tests/conformance/test_amf_event_exposure.cpp` has seven `AmfEventExposure.*` tests of the report
  builder. They cover a subscribed UE's RM state plus NR location, absent options as ONE_TIME, anyUE
  with the exclude list, another UE and PERIODIC producing nothing, maxReports counting down to an
  inactive last report, expiry, and deregistration.
- `AmfNgapTestGnb.RegistrationIsNotifiedToNamfEventExposureSubscribers` (in
  `tests/integration/test_amf_ngap_handover.cpp`) runs end to end:
  1. It subscribes to the real AMF for the test SUPI and registers the UE through the test gNB.
  2. It asserts the AmfEventNotification that reaches the subscriber's eventNotifyUri: the
     correlation id, rmState REGISTERED, and an NR location with a 9-digit cell id.
- The changed files were syntax-checked locally against the build's compile database. The tests run
  in CI; they were not run locally, because this machine is a CI runner.

**Disclosed, not implemented.**

- `groupId` targets are not matched (that needs the UDM's group membership); nor are subscriptions
  that name only a `gpsi` or `pei`.
- PERIODIC subscriptions are stored and never reported.
- `immediateFlag`, and the ONE_TIME LOCATION_REPORT "current location of the UE after the
  subscription" of TS 29.518 5.3.2.2.2, are not sent. The AMF keeps no per-UE last-known location
  outside the LI POI.
- Event filters (`areaList`, `locationFilterList`, `presenceInfoList`, ...) are ignored. Every
  matching event is reported.
- Only an NR location is reported; an E-UTRA or non-3GPP location is not.
- The other event types are not generated: CONNECTIVITY_STATE_REPORT, REACHABILITY_REPORT, the
  trends reports and the rest of the 25.
- The SUBSCRIPTION_ID_CHANGE/ADDITION notifications need an AMF change, which the lab does not have.
- The STEN termination notification is not sent.
- A ServiceRequest reconnect (ADR-0393's disclosed gap) does not report a location.
- The Namf_EventExposure `Location` header is still a relative path. Making it absolute (REVIEW-5ae0ef1
  SBI-05) is out of scope here.
- Delivery is best effort: there is no retry, and nothing is persisted across an AMF restart (the
  stores are in memory, ADR-0015).

**Rejected alternatives.**

- *Send from the NGAP thread.* That would be one blocking HTTP/2 call per subscriber inside the
  registration procedure. A slow consumer would delay the REGISTRATION ACCEPT.
- *Reuse the PCF's `BoundedWorker`.* NFs do not include another NF's private headers (CLAUDE.md).
  The AMF's worker is a few lines inside the notifier.
- *Report from the UE context store instead of NGAP.* The store does not know about the location
  changes, and the NGAP points are where TS 23.502 4.15.4.2 places the events.
