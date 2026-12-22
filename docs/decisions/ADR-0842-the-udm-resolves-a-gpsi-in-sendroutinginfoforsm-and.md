## ADR-0842: The UDM resolves a GPSI in SendRoutingInfoForSM and notifies SMS reachability and memory-available events

**Date:** 2026-12-22. **Status:** Proposed.

**Context.** Step 5 of the N1-N100 program is SMS with a message centre (SMS-SC, SMS-IWMSC and
SMS-GMSC over SBI, TS 23.540 V19.2.0). The user chose (2026-12-22) to build it in three PRs, UDM
first, then the SMSF, then the new SMSC NF, so the SMSC can be tested phone to phone when it lands;
its store-and-forward queue goes in PostgreSQL. Two things the SMS-GMSC needs from the UDM were
missing:

- `Nudm_UECM_SendRoutingInfoForSM` looked registrations up by the raw `{ueId}`. The SMS-GMSC asks
  with the recipient's GPSI (TS 23.540 5.1.2 step 3) and the SMSF registers under the SUPI, so the
  query always answered 404.
- `Nudm_EE` stored subscriptions but sent no notification at all, and nothing raised
  `UE_REACHABILITY_FOR_SMS` or `UE_MEMORY_AVAILABLE_FOR_SMS`, the two events an SMS-GMSC waits on
  after a failed delivery (TS 23.540 5.1.5 step 11, 5.1.8, 6.2.3).

**Decision:**

- One GPSI -> SUPI resolver in the UDM: the UDR's Identity Data (`GET
  /subscription-data/{ueId}/identity-data`, `IdentityData.supiList`, TS 29.505; already used by
  SDM `id-translation-result` since ADR-0498, which now calls the same resolver). A SUPI-shaped
  identity (imsi-, nai-, gci-, gli-) is used as it is.
- `SendRoutingInfoForSM` resolves `{ueId}` first; a GPSI with no SUPI at the UDR is `404
  USER_NOT_FOUND`. The response's `supi` is the resolved SUPI. A known UE with no SMSF or IP-SM-GW
  registered stays `404 CONTEXT_NOT_FOUND`, as before.
- An EE subscription with a `UE_REACHABILITY_FOR_SMS` or `UE_MEMORY_AVAILABLE_FOR_SMS`
  monitoring configuration made with a GPSI is resolved at subscribe time (unknown GPSI: `404
  USER_NOT_FOUND`), so an SMSF registering under the SUPI finds it.
- Triggers (TS 23.540 5.1.8 step 2): an SMSF registration (PUT `smsf-3gpp-access` /
  `smsf-non-3gpp-access`) raises `UE_REACHABILITY_FOR_SMS` with
  `reachabilityForSmsReport.smsfAccessType` `3GPP_ACCESS` / `NON_3GPP_ACCESS`; an SMSF registration
  update (PATCH) with `ueMemoryAvailableInd: true` raises `UE_MEMORY_AVAILABLE_FOR_SMS`.
- Notification: TS 29.503 `eventOccurrenceNotification`, a POST of a `MonitoringReport` array
  (`referenceId`, `eventType`, `timeStamp`, and `gpsi` when the subscription was made with one) to
  the subscription's `callbackReference`, on a one-thread worker so the SMSF's registration answer
  does not wait for the SMS-GMSC. No OAuth2 token on the callback (TS 29.500 6.7.3); mTLS with the
  UDM's certificate.
- TS 23.540 5.1.8 steps 3-4: once notified, the UDM deletes the subscription. A subscription that
  also monitors other events is kept (only the SMS event is reported).

**Disclosed simplifications / not conformant yet:**

- The UE becoming reachable through the AMF (`Namf_EventExposure` reachability, TS 23.540 5.1.5
  step 12 and 5.1.8 step 2 "from AMF") is not a trigger: the UDM does not subscribe at the AMF.
  Only the SMSF registration and update raise the events.
- No reachability flags are kept: the UDM notifies whenever a subscription exists, without first
  recording a failed delivery reported through `Nudm_ReportSMDeliveryStatus`.
- A failed notification is logged and dropped (no retry); the subscription is already deleted.
- `maxAvailabilityTime` and `reachabilityForSmsCfg` (`REACHABILITY_FOR_SMS_OVER_IP`) are not used.
- Subscriptions stay in memory, as all UDM EE subscriptions are today.

**Tests.** `UdmSmsRoutingIntegration.GpsiRoutingInfoAndSmsReachabilityNotifications`
(`tests/integration/test_udm_sms_routing.cpp`): real NRF, UDR and UDM processes; the test is the
SMS-GMSC, with its own HTTP/2 callback server. It covers an unknown GPSI (routing and EE: 404), an
EE subscription by GPSI before any SMSF, routing with no SMSF (404), the SMSF's registration giving
one notification with the GPSI and access type, the subscription deleted afterwards, routing by
GPSI naming the SMSF, and `UE_MEMORY_AVAILABLE_FOR_SMS` by SUPI raised only by
`ueMemoryAvailableInd: true`.

**Verified (2026-12-22, local build of this branch):** the new test passes; all 59 `Udm*` tests
of `integration_tests` pass (they include `UdmSdmGapClosure236Integration`, whose GPSI path now
uses the shared resolver); `tsctsf_e2e_integration_tests` (4 tests, GPSI -> SUPI through the UDM)
pass. Two mutants fail the new test: the SMSF registration not notifying (no notification
arrives) and SendRoutingInfoForSM using the raw `{ueId}` (404 instead of 200 by GPSI). The
notification worker's queue is bounded by the EE subscription store's quota: each subscription is
taken from the store once. Full CI not yet run.

**Rejected alternatives.**

- *Resolve the GPSI at notification time instead of at subscribe time*: every SMSF registration
  would query the UDR once per GPSI-keyed subscription in the store. Rejected: resolving once is
  cheaper, and an unknown GPSI is refused at subscribe time, where the consumer can act on it.
- *A UDM-side GPSI index built from the `gpsis` of am-data*: a second copy of subscriber data in
  the UDM that goes stale on provisioning changes; ADR-0498 already chose the UDR's Identity Data.
- *Send the notification inline in the SMSF's registration handler*: the SMSF's answer would wait
  for, or time out on, the SMS-GMSC. Rejected for the worker.
