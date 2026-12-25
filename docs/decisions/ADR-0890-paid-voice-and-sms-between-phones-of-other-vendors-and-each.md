## ADR-0890: Paid voice and SMS between phones of other vendors, and each service settled at its own price

**Date:** 2026-12-25. **Status:** Proposed.

**Context.** Gap ADV-02 of ADR-0860 asks that a paid call and a paid SMS work with another vendor's peers, and that the
media, the records, the balance and the bill agree. Until now both ends of our voice and SMS tests were our own code. Two
tests with other people's software found five faults in ours.

**The tests.** `scripts/test/voice-in-containers.sh`: two Asterisk servers (with PJSIP, as IMS phones), each behind a
UERANSIM phone, register over IPsec and talk for 20 s. `scripts/test/sms-in-containers.sh`: two phones whose SMS protocols
(CP, RP, TP) are libosmocore's, behind UERANSIM phones, send each other eight SMS through the AMF, SMSF and SMSC. All
programs run in their own containers, as separate processes; nothing of them is in this repository except how to build them,
and `sms_phone.c`, which connects libosmocore to the phone.

**Decision:**

1. **Each rating group is settled at its own price.** The CHF kept one sum of money and one sum of units for a session. So
   0.41 MB of speech at 0.10 EUR/MB beside data at 0.01 EUR/MB cost 0.005 EUR in the place of 0.0415; another mix costs too
   much. ADR-0849 had disclosed this; for a paid call it is a wrong bill. Now the grants, the pooled units and the evidence
   are kept per rating group (`rg:<n>:…` in the session's hash, `ratingGroups` in the evidence), and the amounts are added,
   then rounded once (ADR-0867). A group that reports use without a grant costs nothing and is logged, unless another group
   pools units for it (ADR-0330). A session that was open during the upgrade is settled as a whole, as before.
2. **Speech from the phone is counted on the call's flow.** ADR-0750 installed only the downlink rule of a flow that is
   added later, because a new uplink rule needed the same tunnel. The SMF now gives the N3 tunnel a Traffic Endpoint (TS
   29.244 5.6.1) when the UPF says it supports it (PDIU), and an added flow gets both rules. At a UPF without it the old
   behaviour stays.
3. **The P-CSCF reaches a phone over the phone's own TCP connection** when it registered over TCP. ADR-0835 sent all
   requests over UDP, and such a phone never rang.
4. **The IMS address pool is a pool of the UPF** (`n6.ue_pools` in `config/upf.json`): the route for 10.46.0.0/16 was
   missing.
5. **The AMF takes "SMS requested" from the whole registration request** in the SECURITY MODE COMPLETE. It is no cleartext
   IE (TS 24.501 4.4.6), so a standard phone sends it only there, and the AMF read only the first, cleartext one: no such
   phone got SMS. The answer is stored with the phone's context, so SMS works after a service request, a handover or a
   restart of the AMF, where the AMF dropped it before. A registration update that asks keeps or activates SMS; one that
   does not ends it (5.5.1.3.4).
6. The simulator's phone passes SMS messages to a program outside (`smsSocket`, fork branch `sms`). It does not read them.

**Not done (disclosed).**

- The radio part of all phones is UERANSIM; no commercial phone was used. The speech is a stored A-law sound at both ends,
  not AMR or EVS. Asterisk does not start before it hears of its dedicated bearer, so the test tells it when UERANSIM has
  it.
- **An Update with several rating groups leaves one row in the CDR table**, that of the last group: the table's key has no
  rating group. The final row has the session's total, and the bill one line for it, not one per service. The amounts are
  right.
- When SMS ends by a registration update or a deregistration, the AMF does not tell the SMSF (Nsmsf_SMService_Deactivate).
- SMS over IMS (IP-SM-GW), a phone in idle that sends an SMS, SMS longer than 160 characters, other alphabets, delivery
  reports to the sender and SMS over 2G or 4G are not in the test. Nor are a call that lasts longer than its first quota,
  and IPv6 calls.
- Bills written before this version used the average price of a session's groups. Nothing corrects them.

**Verified (2026-12-25).** Call: each phone hears 99.9 % of the other's sound; 20.5 s; no readable INVITE between phone and
P-CSCF; both phones' speech is on the call's flow in both directions; the call costs 0.007 EUR, once. SMS: eight messages,
one of 160 characters, arrive with their text and the sender's number; 0.40 EUR for each phone (0.05 for each message sent
or received). In both, the records, the balance and the bill have the same amount and nothing stays held.
`AmfSmsRegistration` passes, and five of its six tests fail with the AMF of before. The 1009 conformance tests pass. Of the
1358 integration tests 1317 pass and 41 were skipped (they need Kafka or databases that this machine does not have). The
other 17 phone tests that need no extra hardware or peers pass, each in an empty output folder: `restarts` had failed when
old logs in its folder were counted too, and the scripts now refuse a folder that is not empty.

**Rejected alternatives.** Our own SMS code (`libs/sms-core`) at the phone: a wrong reading of the standard would be on both
sides. The Osmocom network programs for 2G: they are another network, not a phone on ours. One price per session with a
warning: the customer still pays the wrong amount. SMS activated for every phone: TS 24.501 allows it only when the phone
asked.
