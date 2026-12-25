## ADR-0895: The AMF tells the CHF about registrations

**Date:** 2026-12-25. **Status:** Accepted. Reference points N41 and N42, step 7 of the N1 to N100 program.

**Context.** The CHF accepted a `registrationChargingInformation` block, but the AMF never sent one, and the CHF kept no record of
a request without a rating group. TS 32.256 V19.5.0 (fetched for this) has the procedures, TS 32.291 the fields.

**The procedures**, TS 32.256 5.2.2.2, all in Post Event Charging (PEC): one Charging Data Request [Event]

1. after the REGISTRATION ACCEPT of an initial registration, a mobility update or a periodic update (5.2.2.2.2);
2. after the phone has deregistered (5.2.2.2.8);
3. for a phone of another network to the CHF of this network, as V-CHF, "roamer in", and to the CHF of its own network, as H-CHF,
   "roamer out", if one is configured (5.2.2.5.2).

**Decision.**

- AMF setting `registration_charging`: `enabled`, `chf_base_url`, `home_chf_base_urls` (by `<mcc>-<mnc>`), `charge` (which of the four
  message types), and how long and how often it tries. The default is off: an upgrade changes nothing, and a large network decides
  itself whether it wants a record of every periodic update.
- PEC only. The phone never waits for the CHF and is never refused by it.
- Workers send. A request that is not taken is repeated with the same idempotency key, later each time, at most a minute apart, so
  the CHF makes one record of it. A 4xx answer other than 401, 408 and 429 is final and logged.
- The request carries SUPI, PEI, location, RAT type, requested and allowed slices, both NGAP IDs, the RAN node, whether SMS is
  allowed, and the AMF ID. The TAI list is left out: the location has the one TAI it consists of.
- The CHF makes a CDR for every one-time event, also of one that asks for no units (5.2.3.2.2): operation `Event`, no rating group,
  no cost, so it is on no bill. The network of the AMF is the serving one, and a roamer's record is marked as roaming.
- On the operator's screen of the AMF, and generated for Compose and Helm. The CHF needs no setting: it charges what it is told.

**Verified** on 2026-12-25: 4 conformance tests (whom the AMF tells, what it says, wrong settings); the AMF with a scripted CHF
whose first answer is a 503 (registration, periodic update, deregistration, the repeated request with its key); the real CHF and
Doris (one CDR for a request sent twice, nothing on the bill; fails without the change); and
`scripts/test/registration-charging-in-containers.sh`: UERANSIM's phone registers, the CHF is stopped, the phone deregisters, the
CHF comes back, and Doris has one CDR of each.

**Not done (disclosed).**

- No phone of another network was registered: N42 and the two roles are tested on the request the AMF builds, not end to end.
- A partner's CHF is called directly, with a token of our own NRF, not through the SEPP. A real partner would not accept that.
- No IEC and no ECUR, where the CHF grants the registration first (5.2.2.2.3, 5.2.2.2.4). No text read here gives the 5GMM cause of
  a refusal.
- No charging of N2 connections and of location reports (5.2.2.3, 5.2.2.4). TS 32.291 has their message types as an integer "specified
  in clause 9.7 of TS 24.501", which lists NAS messages, not N2 messages.
- What waits for a CHF is in the AMF's memory: a stop of the AMF loses it. More than `max_queued` waiting events are lost and logged.
- The AMF charging profile of the CHF's answer is not read. The CHF is configured, not chosen by the PCF, the UDM or the NRF (5.1.3).
- GPSI, mobility restrictions, MICO mode and rejected slices are not sent.
- Only a deregistration by the phone: the AMF has no other yet.

**Rejected alternatives.** Wait for the CHF before the REGISTRATION ACCEPT: PEC is for afterwards, and a slow CHF would keep phones
out. On by default: many more records, for operators who may not use them. A spool on disk as the SMSF
has: these records carry no money.
