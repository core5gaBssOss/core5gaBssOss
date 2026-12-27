## ADR-0926: The MMSC charges sending and fetching a multimedia message on N100

**Date:** 2026-12-27. **Status:** Accepted. Reference point N100, step 8 of the N1 to N100 program.
Builds on [ADR-0848](ADR-0848-sms-is-charged-on-n46-reserved-first-and-paid-when-delivered.md) and ADR-0862 (SMS charging and what happens when the CHF or the SMSF fails).

**Context.** The CHF accepted MMS charging, but nothing sent it: there was no MMS node. TS 23.501 4.2.7 names N100 between the two.

**The procedures.** TS 32.270 V19.0.0 5.4.2.2 (submission, IEC) and 5.4.2.3 (retrieval: IEC, ECUR and PEC); the charging information of
its table 6.4.2.1 in `TS32291_Nchf_ConvergedCharging.yaml`. Phones: OMA-TS-MMS_ENC-V1_3-20110913-A 6.1 and 6.3,
OMA-TS-MMS_CTR-V1_3-20110913-A 8.2.

**Decision.**

- **A new function, `nfs/mmsc`.** Phones speak MM1 with it over HTTP/1.1: `M-Send.req`, a GET of a message, `M-Acknowledge.ind`. Messages
  are in its own PostgreSQL.
- **The network says who a phone is.** The BSF knows whose session has the address the request comes from. What the phone writes in `From`
  is replaced by its number.
- **Nothing goes without the CHF's consent.** A message is stored before the CHF is asked and can be fetched only afterwards. The sender
  pays for each recipient at once (IEC); each recipient pays for fetching.
- **Fetching is ECUR by default**: the price is held, and charged when the phone confirms. A connection that breaks costs nothing.
  `mms_charging.retrieval_mode` chooses IEC or PEC instead.
- **Nobody pays twice.** The same `M-Send.req` sent again gets the first answer. A message that is fetched again before it is confirmed is
  in the same charging session, and one that was paid costs nothing more.
- **A phone that never confirms pays all the same** after `acknowledge_seconds`, because the whole message was sent to it. Neither
  specification says what to do then; without this rule every message would be free for such a phone.
- **The library `event_charging`** is the SMSF's charging client, moved: repeats with the same key, and a spool on disk. The SMSF uses it
  too now. An MMSC that dies between sending and confirmation gives the money back.
- **The CHF reserves the number of units that a session asks for**, not a whole price unit: with a price per 100 messages, one message
  held the money of 100. A 201 that says for the rating group that nothing is granted counts as a refusal, and that session is ended.
- At the NRF the MMSC is an `AF`: TS 29.510 has no type for an MMS node.
- On the bill it is "MMS". API calls (N44) were called "Data usage" there; they are "API calls" now.

**Rejected.** Letting the phone name itself (`From`, or a header): anybody could send at somebody else's cost.

**Verified** on 2026-12-27.

- `MmscPdu.*`: PDUs written octet by octet from the specification, cut at every place and changed at random.
- `MmscCharging.SaysWhoSentWhatToWhom`: the charging information, read back through the generated type.
- `Mmsc.*`: real NRF, CHF and MMSC with a scripted balance. Each test ends on the money: sending and fetching, an empty account, three
  recipients, a lost answer, no confirmation, an MMSC that is killed, IEC and PEC, and what is refused.
- `SmsCharging.*`: the SMSF with the moved library.

**Not done (disclosed).**

- **A phone isn't told that a message waits** (`M-Notification.ind`, a WAP push in an SMS), so no commercial phone fetches one by itself.
  A message is at `/{Message-ID}`. No real phone was tried.
- Recipients are numbers of this network in international form. No e-mail (MM3), no other network (MM4), no short codes, no services (MM7).
- No delivery or read reports, forwarding, cancelling, MMBox, reply charging, or adaptation of the content.
- User location, time zone and radio type aren't in the charging information: nothing tells them to the MMSC.
- One instance at a time: a message that waits for its confirmation is in memory. In Helm no spool is set, so a restart there loses what
  the CHF hadn't taken.
- The UPF has to route the phones' packets to the MMSC without address translation. No lawful interception at the MMSC.
