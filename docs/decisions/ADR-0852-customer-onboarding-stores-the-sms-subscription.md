## ADR-0852: Customer onboarding stores the SMS subscription

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** The AMF asks the UDM for `sms-data` and the SMSF for `sms-mng-data` before they allow SMS
(ADR-0845). Customer onboarding wrote neither, so a customer created through a TMF641 order could not use
SMS; only the seeded test subscribers could.

**Decision.** `bss/provisioning` adds two documents to what it writes at the UDR, named as in
TS29503_Nudm_SDM.yaml: `SmsSubscriptionData.smsSubscribed` and
`SmsManagementSubscriptionData.moSmsSubscribed` / `mtSmsSubscribed`. A network profile decides with
`sms: {mo, mt}`; without it both are allowed. The UDR's provisioning API (our own, ADR-0382) takes them as
`smsData` and `smsMngData`. Both are optional there, and a request without them leaves what is stored.
The operator can now edit the network profiles on the screens.

The UDR also stores, in the same transaction, the Identity Data (TS29505_Subscription_Data.yaml `IdentityData`)
of the subscriber and of their number, taken from `gpsis`. The SMSC finds the recipient of an SMS through it (TS 23.540
5.1.2); without it an onboarded customer could send SMS but not receive any. When a number changes or moves to
another subscriber, it leads to the new one only.

**Not done (disclosed).** The barring and roaming flags of TS 29.503 have no profile setting. Customers
onboarded before this version get SMS when their network data is written again.

**Rejected alternative.** A default "allowed" in the UDM for a missing document: it would hide missing data
and allow SMS to a customer who did not buy it.

**Verified.** `UdrOamProvisioning` tests: the profile decides, a wrong type is refused, and with the real UDR and database both documents are read back over Nudr. The number leads to its subscriber, and only to the new one after it changes or moves. Not tested: an SMS from a customer created through an order, end to end.
