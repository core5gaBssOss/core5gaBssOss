## ADR-0662: SMF Nsmf_EventExposure PDU_SES_EST/PDU_SES_REL delivery and UPF_EVENT relay to Nupf_EventExposure, the SMF part of UE Communication analytics

**Date:** 2026-12-03. **Status:** Proposed.

**Context.** UE_COMMUNICATION is the second PR of three in the order the user approved on
2026-12-03 (UPF ADR-0661, SMF, NWDAF). TS 23.288 V19.7.0 6.7.3.4 step 2c: the NWDAF subscribes
via the SMF "to UPF information on SUPI", and the SMF subscribes on the UPF (step 2d, TS 23.502
V19.9.0 4.15.4.5.2). Table 6.7.3.2-1 also takes the session's identity and lifecycle from the
SMF (UE ID, S-NSSAI, DNN, PDU Session ID, PDU Session status).

TS 23.502 5.2.26.2.1 fixes the mechanism for User Data Usage Measures: "SMF shall use Service
Based Interface subscription service operation to subscribe this UPF event".

The SMF's Nsmf_EventExposure (ADR-0201) stored subscriptions and delivered only QOS_MON
(ADR-0379). Its header said "nothing in this build ever fires" for the other events.

**Decision:** The pure logic is in `nfs/smf/src/ee_relay.{hpp,cpp}`. The routes and the session
hooks are in `main.cpp`.

1. **PDU_SES_EST / PDU_SES_REL.**
   - When CreateSMContext answers 201, and when the SM context is removed (`remove_sm_context`, the
     one release path), every stored subscription with that event is notified, provided its target
     matches: `supi` equal, or `anyUeInd`. Its `dnn`, `snssai` and `pduSeId` filters must match
     too.
   - The notification is POSTed to `notifUri` as NsmfEventExposureNotification `{notifId,
     eventNotifs}`. The EventNotification carries `event`, `timeStamp`, `supi`, `pduSeId`, `dnn`,
     `snssai` (when the context has it) and `ipv4Addr`.
2. **UPF_EVENT relay (4.15.4.5.2 step 4).** A subscription with UPF_EVENT is relayed to the UPF of
   every live session it targets before the SMF answers 201. It is relayed again for each later
   session at establishment.
   - **The UPF subscription.** One Nupf_EventExposure CreateEventSubscription per session, with:
     - `eventList` = the subscription's `upfEvents`;
     - `eventNotifyUri` = `notifUri` and `notifyCorrelationId` = `notifId`, so the UPF notifies
       the consumer directly (step 5);
     - `ueIpAddress` = the session's UE IPv4, plus `supi`, `dnn`, `snssai` and `nfId`;
     - `eventReportingMode` from `notifMethod` (PERIODIC and ONE_TIME as they are,
       ON_EVENT_DETECTION or absent → CONTINUOUS), `repPeriod`, `maxReportNbr` → `maxReports` and
       `expiry`. `ImmeRep` sets each event's `immediateFlag`.
   - **Finding the UPF.** By Nnrf_NFDiscovery `service-names=nupf-ee`, picking the instance whose
     `ipv4Addresses` holds the session's N4 peer. This uses the `nfServices` the UPF registers
     since ADR-0661. Each call carries an `nupf-ee` token.
   - **Withdrawing.** Each UPF subscription's Location is kept against the SMF subscription and
     the session. Unsubscription, replacement (PUT) and session release DELETE them at the UPF.
   - **Failures.**
     - A UPF refusal (400) fails the create with 400 OPTIONAL_IE_INCORRECT and the UPF's detail.
     - No UPF found, or no answer, gives 502 INBOUND_SERVER_ERROR (TS 29.500 Table 5.2.7.2-1).
     - In both cases every UPF subscription already made for the subscription is withdrawn and
       the subscription is not stored.
   - **What the SMF refuses itself.** No `supi` (e.g. `anyUeInd`), or a UPF_EVENT without
       `upfEvents`: 400 OPTIONAL_IE_INCORRECT with the member in `invalidParams`.
3. **Establishment and release never wait** on a consumer or a UPF. Their work runs on a single
   worker thread with a bounded queue of 1024. A task offered to a full queue is dropped and
   logged.

`SmContextStore` gains `snapshot_with_refs()`, so the relay knows each live session's
smContextRef.

Disclosed simplifications, stubs and non-conformance:

- **Target.** One SUPI only for UPF_EVENT. The any-UE flow (4.15.4.5.3), group targets and GPSI
  are not served. Filters other than `dnn`, `snssai` and `pduSeId` (DNAI, UPF ID, SSID/BSSID, Area
  of Interest, `appIds`) are not applied.
- **S-NSSAI.** It reaches the notifications and the UPF subscription only once the SM context
  stores it. ADR-0660 (#118) adds `sNssai` to the stored context; until that merges it is absent.
- **No UPF relocation handling** (4.15.4.5.6). No I-SMF.
- **Notifications** are not retried, do not follow redirects and carry no token (TS 33.501
  13.4.1.0). PDU_SES_EST/REL are sent for sessions established or released after the
  subscription, never as an immediate report of existing sessions.
- **Replacement.** A PUT withdraws the old UPF subscriptions before relaying the new ones. If the
  new relay fails, the subscription stays stored, replaced, with no UPF subscriptions, and the
  PUT answers the failure.
- **Dropped work.** If the 1024-task queue is full, a PDU_SES_EST/REL notification or a
  relay/withdrawal is dropped. That is logged, not reported to the consumer.
- **ON_EVENT_DETECTION maps to the UPF's CONTINUOUS,** which this build's UPF refuses for
  USER_DATA_USAGE_MEASURES (ADR-0661). The NWDAF part uses PERIODIC.

**Rejected alternatives.**

- *Have the NWDAF subscribe to the UPF directly by UE IP* (4.15.4.5.5). The NWDAF knows the SUPI,
  not the UE IP or the serving UPF; step 2c is via the SMF.
- *Provision the UPF subscription over N4 (Session Reporting Rule).* TS 23.502 5.2.26.2.1 uses N4
  SRRs for QoS Monitoring. For User Data Usage Measures it says the SMF "shall use Service Based
  Interface subscription".
- *Send the notifications on the HTTP/2 thread.* CreateSMContext's 201 would then wait on any
  slow consumer.
- *Accept a UPF_EVENT subscription even when the UPF refuses it.* The consumer would wait for
  reports that never come.

**Verified** (2026-12-03, this branch):

- `SmfEeRelay.*` in `tests/conformance/test_smf_ee_relay.cpp`, 6 tests, passed locally (built
  standalone). They cover target and filter matching and the notification shape, the UPF
  subscription body (TS29564 members, the trigger mapping, ImmeRep), the SMF's own refusals,
  picking the nupf-ee endpoint from a SearchResult, the link bookkeeping, and the bounded
  dispatcher.
- The changed SMF sources compile syntax-only. No test runs the SMF binary against a UPF for this
  relay yet; the NWDAF PR's end-to-end test (NWDAF → SMF → UPF) is where that runs. The full
  suite was not run locally.
