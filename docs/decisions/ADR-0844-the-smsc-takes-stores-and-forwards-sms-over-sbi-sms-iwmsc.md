## ADR-0844: The SMSC takes, stores and forwards SMS over SBI: SMS-IWMSC, SC and SMS-GMSC

**Date:** 2026-12-22. **Status:** Proposed.

**Context.** Step 5a-1 of the N1-N100 program, the last of three SMS PRs (UDM ADR-0842, #285; SMSF
ADR-0843, #286). The SMSF sends a phone's SMS to an SMS-IWMSC, and the UDM routes and alerts for an
SMS-GMSC, but neither existed. The user approved the procedure list (TS 23.540 V19.2.0 5.1.2,
5.1.5, 5.1.8, 5.2.2, 5.2.3) and chose PostgreSQL for the queue (2026-12-22).

**Decision:** a new NF, `nfs/smsc`: SMS-IWMSC, SMS Service Centre (SC) and SMS-GMSC in one process.

- It registers at the NRF as `SMS_IWMSC` with `niwmsc-smservice`. The SMS-GMSC role only consumes
  services, so it has no registration of its own. The lab certificate carries `DNS:sms-iwmsc`.
- MO (5.2.2): `POST /niwmsc-smservice/v1/mo-sm-infos/{supi}/sendsms`
  (`TS29579_Niwmsc_SMService.yaml`). The SMS-SUBMIT is decoded, the sender's MSISDN is read from the
  UDM (`id-translation-result`) for TP-OA, and the SMS-DELIVER is committed to PostgreSQL. Only
  then does the 200 carry the SC's RP-ACK. Refusals use the causes of TS 29.579 table 6.1.7.3-1.
- MT (5.1.2): worker threads claim a message, ask `Nudm_UECM_SendRoutingInfoForSM`, and send
  `Nsmsf_SMService_MtForwardSm`. RP-ACK ends it as delivered; RP-ERROR other than #22 and an
  unknown subscriber end it as failed.
- Absent or memory full (5.1.5 step 11, 5.1.8): the SMSC subscribes at the UDM (Nudm_EE) for
  UE_REACHABILITY_FOR_SMS or UE_MEMORY_AVAILABLE_FOR_SMS and delivers when notified. A retry timer
  (`retry_seconds`) runs too, so a lost notification does not strand a message.
- Queue: one message at a time per recipient, oldest first, claimed with a lease
  (`FOR UPDATE SKIP LOCKED`). A lease that runs out makes the message claimable again, so delivery
  is at least once: a phone can get a duplicate if the SMSC dies between the phone's answer and
  the commit.
- `nfs/smsc/schema.sql` is the one copy of the DDL: embedded in the binary, which applies it at
  start, and migration 0001 of the store `smsc` (ADR-0762).
- Addresses are names, not IPs, because the SBI client verifies the peer's name and lab
  certificates name the NF. The UDM's callback URI comes from `self_base_url`. The compose and Helm
  configs of the SMSF set `mo_sms.iwmsc.base_url` to `https://smsc:7832`: the NRF's answer holds
  the SMSC's IP address, and `smsc` cannot be registered as `fqdn` (the TS 29.571 `Fqdn` pattern
  needs two labels). On one host the SMSF still discovers the SMSC at the NRF.

**Disclosed simplifications / not conformant yet:**

- The UDM and the SMSF are reached at configured base URLs. The `smsfInstanceId` in the routing
  answer is not turned into an address, so there is one SMSF per SMSC.
- The SMSF does not register itself at the UDM (TS 23.502 4.13.3.1, N21). **Until it does, every
  recipient outside the tests is "absent" and its message waits**; the end-to-end test makes that
  registration for the SMSF. This is the next SMS step.
- `Nudm_UECM` SM delivery status is not reported: the YAML gives `smStatusReport` as a plain
  string and the text that defines its values is not on disk.
- No SMS-STATUS-REPORT (TP-SRR), no duplicate detection (TP-RD), no SMS-COMMAND (403
  FACILITY_NOT_SUPPORTED), no absolute or enhanced TP-VP (the default validity applies).
- TP-DA must be an international or unknown type of number; the RP-DA is not checked.
- Not built: SMS Router, IP-SM-GW (SMS over IMS), number portability, SMS from the NEF, MAP or
  Diameter fallback, and SMS charging (N46, TS 32.274).
- A lawful interception point at the SMSC is not built; the SMSF has one (ADR-0486).

**Tests.**

- `tests/conformance/test_smsc.cpp` (13): TPDU decoding and layout, relative validity and its cap,
  every refusal cause used, the RP-ACK report, the MT payload, and what each UDM, SMSF and phone
  answer leads to.
- `tests/integration/test_smsc_e2e.cpp` (3), with the real nrf, udr, udm, smsf, smsc and PostgreSQL
  and an AMF stand-in: phone to phone; an absent recipient delivered after the UDM's alert; an
  unknown recipient fails.

**Verified (2026-12-22, local build of this branch):** `smsc_conformance_tests` 13 of 13,
`smsc_e2e_integration_tests` 3 of 3, `smsf_mo_iwmsc_integration_tests` 3 of 3. With a wrong
`self_base_url` the absent-recipient test fails, so it does depend on the callback. `schema.sql`
applies twice to an empty database. The compose files parse and the Helm charts of the SMSC and
SMSF lint. **Not verified:** the Docker image was not built, compose and Helm were not started,
there is no restart or two-replica test, no load test, and full CI has not run.

**Rejected alternatives.**

- *Valkey for the queue*: the user chose PostgreSQL; an accepted SMS must survive a restart.
- *RP-ACK after delivery*: the SC's report says that the SC has the message (TS 23.040), and a
  phone would time out waiting for an absent recipient.
- *Three NFs (IWMSC, SC, GMSC)*: TS 23.540 defines no SBI service between them.
- *The container's IP in every certificate*: the lab PKI would depend on compose's addressing, and
  a pod's IP is not known in advance.
