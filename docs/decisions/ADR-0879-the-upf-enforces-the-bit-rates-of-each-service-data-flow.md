## ADR-0879: The UPF enforces the bit rates of each service data flow (QOS-01)

**Date:** 2026-12-24. **Status:** Accepted. Closes gap QOS-01 of ADR-0860. Amends ADR-0745 and ADR-0846.

**Context.** The PCF gives a service data flow a maximum bit rate (MBR), and a GBR flow also a guaranteed one. The SMF sent
the MBR to the UPF, which did not enforce it (disclosed in ADR-0745). TS 23.501 5.7.1.8: "The MBR is enforced in the UPF". A
non-GBR flow with a rule of its own was also outside the Session-AMBR, which 5.7.2.6 has for all non-GBR flows together. New
rates for a running flow ended the flow and started another one.

**Decision.**

- The UPF has a token bucket for each flow and direction, filled at the MBR of the flow's QER. A packet over it is dropped and
  not counted. The bucket holds one second, as that of the session does.
- The rules of a non-GBR flow name the session's QER too, so both limits hold for it. A GBR flow has only its own.
- The QER of a GBR flow also has the guaranteed rate (TS 29.244 8.2.9).
- When the PCF changes only the bit rates of a flow, the flow stays. The SMF sends an Update QER to the UPF that has it. For a
  GBR flow the UE gets a changed flow description (TS 24.501 9.11.4.12, operation code 011) and the gNB the new QoS profile.
  A decision that has only `qosDecs` is applied to the flows that use them (TS 29.512 4.2.6.1).
- A rate above 65,535 kbit/s goes to the UE in units of 1 or 64 Mbps. Before, a session with such a GBR flow was refused.

**Rejected alternatives.**

- Limiting only the downlink, which is what 5.7.1.8 asks of the UPF for the rate of a GBR QoS flow (MFBR): the MBR of a service
  data flow is for both directions, and here each flow has a QoS flow of its own, so both rates are the same.
- Shaping (queueing) instead of dropping: more memory and delay per flow. The session's limit drops too.
- Taking the guaranteed rate out of the Session-AMBR: 5.7.2.6 keeps the two apart.

**Not done (disclosed).**

- The UPF reserves nothing for a guaranteed rate and does not refuse a flow when its link is full. The guarantee here is that
  the session's own traffic does not take it. What the radio does with it is up to the gNB.
- The uplink of a flow that is added during a session is not limited on its own, since it has no uplink rule (ADR-0750).
- When the gNB or the UE refuses the new rates of a GBR flow, the UPF keeps the new ones.
- With the XDP program the uplink of a GBR flow still counts in the session's limit.
- The averaging window is not read. The gNB of UERANSIM does not handle the N2 request that changes a flow, so for a GBR
  flow the messages to the UE and the gNB are checked by their encoding only.
- A rate that only one direction has is sent as 0 for the other one. This UPF reads 0 as no limit, another one may not.

**Verified.** `scripts/test/flow-rates-in-containers.sh` with a UERANSIM phone, a session of 20 Mbit/s and 30 Mbit/s offered to
each of three streams, in kbit/s of IP packets, uplink and downlink:

| | non-GBR flow alone | GBR flow under load | all non-GBR traffic under load |
|---|---|---|---|
| Before: limits 6,000 and 8,000 | 6,000 / 5,999 | 7,998 / 7,999 | 19,999 / 19,997 |
| After the PCF's change: 3,000 and 12,000 | 2,999 / 2,999 | 11,999 / 11,999 | 20,002 / 20,002 |

With the UPF of before, the same test stops at the first figure: 19,999 where 6,000 is the limit. `UpfSdf`, `SmfPccFlows` and
`PduSessionModification` have a test each for the bucket, the rules and the messages. 925 conformance and 246 integration
tests pass, `upf-datapath-in-container.sh`, and `breakout`, `idle-phone`, `upfs`, `lifecycle`, `slices`, `restarts`,
`credentials` and `traffic` `-in-containers.sh`.
