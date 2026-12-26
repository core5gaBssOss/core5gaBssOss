## ADR-0919: Visitors are charged by their home network: N47

**Date:** 2026-12-26. **Status:** Accepted. Reference point N47, step 8 of the N1 to N100 program. Builds on
[ADR-0915](ADR-0915-the-nrfs-of-two-networks-work-together-n27.md).

**Context.** A visitor who uses the internet directly in the visited network (local breakout) has its account at home. Our SMF asked our
own CHF for quota, which does not know the visitor.

**The procedures.** TS 32.255 V19.7.0 clauses 5.1.9.1, 5.1.9.2 and 5.2.2.18.2 to 5.2.2.18.4 with table 5.2.1.20-1, scenario "N40+N47",
over `TS32291_Nchf_ConvergedCharging.yaml`.

**Decision.**

- As the visited network: for a subscriber of a partner network the SMF opens two charging sessions. The first is at our own CHF, by QoS
  flow and without quota (`roamingQBCInformation`), as the record for the settlement between the operators. The second is at the home CHF,
  by service and with quota. Only that one decides what the visitor may use.
- Both must be there. When one CHF gives no answer, the visitor gets no session, and what was opened is closed again.
- The home CHF is configured for each partner network and is asked through the SEPPs. Subscribers of a network without an entry are
  charged at our CHF as before.
- Two networks can give the same `ChargingDataRef`. The SMF therefore keeps that of a partner together with its network.
- As the home network: a partner's SMF may only charge our subscribers, only while it serves them itself, and only in the charging
  sessions that it opened. Everything else is answered with 403 or 404. The partner's name comes from our SEPP.
- The CHF writes a first and a last CDR for a session that is charged by QoS flow, with the volume and without a price.

**Verified** on 2026-12-26. `NrfOtherNetworks.AVisitorIsChargedAtItsHomeNetworkAndRecordedHere`: a real SMF in network 001-01 and a real CHF in
001-02, with real NRFs and SEPPs of both. The visitor used 600 kB and 200 kB on two QoS flows; the home CHF held 2 USD and charged 0.80,
the visited CHF got both volumes by QoS flow. It also covers requests that a partner may not send, and a home CHF that is gone.
`ReleaseCdrAmount.AVisitorsSessionIsRecordedAndNotBilled` with a real CHF and Doris: two CDRs, the last one with 800,000 octets and no
price. `VisitedCharging.*` has the rules without processes.

The tests found an older mistake: when a new service of a session took over the usage counter of one that had ended, its first usage
reports were taken for repeated ones and not charged by an update (`ChargingSessions.TheFirstReportOfANewFlowIsNoRepeatOfTheOldOnes`).

**Not done (disclosed).**

- The record at our own CHF has its usage at the end of the session only. A visitor's session that lasts for days is not seen there before.
- The "Roaming Charging Profile" is not negotiated. Both networks use their own triggers.
- The usage by QoS flow comes from the counters by service. Where services share a QoS flow they are added up. What a service used that
  ended before the session is reported without its QoS flow, and what is not charged online is not counted.
- The home CHF comes from the settings, not from an NRF discovery.
- Home routed sessions (N16) and the way from CHF to CHF (N107).
- No real phone has roamed: our AMF does not register visitors at their home network yet.

**Rejected alternative.** To have our CHF pass the requests on to the home CHF (N107): TS 32.255 allows either, for each agreement. With N47
there is one hop less in every quota request, and the home network's quota needs no second bookkeeping here.
