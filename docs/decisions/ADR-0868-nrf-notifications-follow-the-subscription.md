## ADR-0868: NRF notifications follow the subscription

**Date:** 2026-12-23. **Status:** Accepted. Closes gap SBI-01 of ADR-0860. Replaces the "every subscriber gets every
event" simplification of the first NRF.

**Context.** The NRF stored `subscrCond` and ignored it. It also ignored `reqNotifEvents`, `notifCondition`,
`validityTime` and the profile's `allowed*` attributes, and it sent those attributes to subscribers, which
TS29510_Nnrf_NFManagement.yaml forbids. A consumer that asked for one SMF heard of every NF.

**Decision.** `nfs/nrf/src/subscription_filter.cpp` decides for each subscriber, from the profile before and after:

- The set: all 17 alternatives of `SubscrCond` (TS 29.510 6.1.6.2.35), and `servingScope`.
- The event: `reqNotifEvents`, and `notifCondition` for profile changes (an array index stands for every element, NOTE 5).
- The requester: the `allowed*` rules used in discovery (ADR-0477). Those attributes are never sent. A subscriber
  that gives only `reqNfInstanceId` has the type of its own registered profile.
- An NF that starts or stops matching: `conditionEvent` `NF_ADDED` or `NF_REMOVED`. It is sent whatever `notifCondition`
  says, or the subscriber's set would be wrong. A subscriber that lost its access gets the old profile, not the new one.
- A subscription ends at its `validityTime`. `nfInstanceUri` is absolute.
- A condition that is none of the alternatives gets 400. One with a member the NRF cannot filter on gets 501, not a
  subscription that is silently too wide.

The NWDAF relied on the fault: with several `nrf_status_nf_types` it subscribed to the first and still heard of
all. It now subscribes to all NFs in that case, because `SubscrCond` has no list of types.

**Not done (disclosed).**

- 501: `mlAnalyticsList`, `pfdData`, `gpsiRanges`, `externalGroupIdentifiersRanges`, `servedFqdnList`, a TAC `pattern`.
- Not used for filtering: `plmnId`, `nid`, `reqSnpnList`, `reqPerPlmnSnssais`, `preferredLocality`, `sharedDataIds`.
- A UPF, NWDAF or DCCF that lists no area counts as serving any. TS 29.510 says so for the AMF, not for these.
- `profileChanges` is not used; the whole profile is sent. One attempt for each notification, and the NRF waits for the
  answer before it answers the NF, so a subscriber that hangs delays registrations.

**Verified (2026-12-23).** `NrfSubscriptionFilter` (9 tests), and with the real NRF over TLS
`NrfNotificationIntegration.EachSubscriberGetsOnlyItsEvents`: subscribers for AMFs, SMFs, a slice, one event type and an
ended subscription each get their own events only. The other NRF tests pass. The NWDAF, DCCF and ADRF tests need databases
that are only in CI.

**Rejected alternative.** Filtering in the subscribers: they would still learn of NFs they may not use.
