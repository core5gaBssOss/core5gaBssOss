## ADR-0845: The SMSF registers at the UDM and checks the SMS subscription (N21)

**Date:** 2026-12-22. **Status:** Proposed.

**Context.** The SMSF never told the UDM which phones it serves. Since ADR-0844 the SMSC asks the
UDM where to deliver, so every recipient outside the tests counted as absent. The user asked for the
registration on 2026-12-22 (step 5 of the N1-N100 program). TS 23.502 V19.9.0 4.13.3.1 steps 7a-7c
and 4.13.3.2, TS 29.540 V19.6.0 5.2.2.2.2 and 5.2.2.3.

**Decision.**

- **Activate** (`PUT /ue-contexts/{supi}`): for each access type that is new to the user's context
  the SMSF sends `Nudm_UECM_Registration` (`smsf-3gpp-access` or `smsf-non-3gpp-access`, with `smsfSbiSupInd`, TS 29.503 5.3.2.2.5), then reads
  the SMS Management Subscription data (`Nudm_SDM_Get`, `sms-mng-data`), authorizes the user, and
  only then creates or updates the context. An access type the AMF no longer lists is deregistered.
- **On a failure** the registrations made by that request are taken back and no context is left: 404
  USER_NOT_FOUND, 403 SERVICE_NOT_ALLOWED (neither direction allowed), else 500 SYSTEM_FAILURE. The
  AMF then does not tell the phone "SMS allowed" (it does so only on 201 or 204, ADR-0486).
- **Deactivate** (`DELETE`): `Nudm_UECM_Deregistration` for each access type of the context. A UDM
  failure is logged; the AMF still gets its 204, since the context is gone.
- **The subscription decides each message** (4.13.3.3 steps 3-5, 4.13.3.6 step 4): an MO SMS that
  is not allowed gets RP-ERROR #50 (not subscribed) or #8 (barred), an MT SMS 403
  SERVICE_NOT_ALLOWED. The SMSC marks such a message failed instead of trying again.
- **A phone that comes back** registers again with its context still in the SMSF, where the spec asks
  for no UDM call. If an MT SMS missed it, the SMSF registers again anyway: that is what makes the
  UDM alert the SMS-GMSC (TS 23.540 5.1.8 step 2). The registration is an idempotent PUT.
- **One Activate or Deactivate at a time per user**, and an MT SMS waits for it (5 s at most): the
  UDM's alert can bring the SMSC back before the context exists.
- **Configuration:** `udm_base_url`, `plmn_id`, `udm_registration_enabled` (true; false only for an
  SMSF without a UDM), `allow_without_sms_subscription_data`.

**`allow_without_sms_subscription_data` is true as shipped, a disclosed choice.** Onboarding
(`bss/provisioning` through the UDR's OAM API) does not write `sms-mng-data`, only the UDR's seeded
test subscribers have it. Refusing a user without it would switch SMS off for every onboarded
subscriber. Set it to false once onboarding writes the data.

**Disclosed simplifications / not conformant yet:**

- No `Nudm_SDM_Subscribe` (step 7c "subscribes"): this project's UDM sends no notification when
  subscription data changes. A changed SMS subscription counts from the next new activation.
- One UDM at a configured address, not discovered through the NRF (step 6).
- The AMF never calls Deactivate, so a registration outlives a phone's deregistration. The SMSC then
  learns from the AMF that the phone is not reachable.
- Barring while roaming (`mtSmsBarringRoaming`, `moSmsBarringRoaming`) is not applied: the AMF does
  not tell the SMSF where the UE is.
- A missing `mtSmsSubscribed` or `moSmsSubscribed` counts as subscribed. TS 29.503 allows that only
  when shared data holds the attribute; shared SMS data is not resolved, and the UDR's seeded
  subscribers carry no `moSmsSubscribed`.
- RP-SMMA (the phone has memory again) is still refused: `Nudm_UECM_Update` with
  `ueMemoryAvailableInd` is not sent, though the UDM takes it (ADR-0842).
- Contexts are in memory. After an SMSF restart the UDM still names it, and an MT SMS finds no
  context until the phone registers again.
- An access type changed through PATCH does not change the registration at the UDM.

**Tests.**

- `tests/conformance/test_smsf_sms_subscription.cpp` (3): which access types to register and
  deregister, what each subscription attribute allows, a refused MO SMS goes nowhere.
- `tests/integration/test_smsf_udm_registration.cpp` (4), the real smsf against a stand-in UDM that
  records each call: order of the calls and one registration per access type, deregistration,
  refusals and their rollback, the missing-data policy, both directions of the subscription.
- `tests/integration/test_smsc_e2e.cpp` (4), real nrf, udr, udm, smsf and smsc: it no longer makes
  the SMSF's registration itself. New: a phone that went out of reach and registers again.

**Verified (2026-12-22, local build of this branch):** `smsf_udm_registration` 4 of 4, `smsc_e2e` 4 of 4, `smsf_mo_iwmsc` 3 of 3,
`li_smsf_e2e` 4 of 4, `amf_sms` 5 of 5, the SMSF and SMS routing tests of `integration_tests` 6 of 6, 44 SMS
conformance tests and 13 SMSC unit tests. With the new registration after a missed message, the wait for an
activation and the MT subscription check taken out of the SMSF, `TheSubscriptionDecidesEachDirection` and
`ReturningRecipientGetsTheMessageWhenTheUdmAlerts` fail, as they should. Not tested: a running Compose or
Helm deployment, restart, load.

**Rejected alternatives.**

- *Read the subscription before registering*: it would save the rollback, but both specs register
  first.
- *Register at the UDM on every Activate*: one more call per registration of every phone, for the
  few that missed a message.
- *Require the subscription data now*: see above.
