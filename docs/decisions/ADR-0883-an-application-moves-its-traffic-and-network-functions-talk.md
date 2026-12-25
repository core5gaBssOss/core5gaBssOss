## ADR-0883: An application moves its traffic, and network functions talk over the SCP

**Date:** 2026-12-24. **Status:** Accepted. Closes gap SBI-02 of ADR-0860. Amends ADR-0878 (local breakout).

**Context.** The SCP, the BSF and the NEF's traffic influence existed, but nobody used them:

- The SCP forwarded nothing, and no NF could send its requests through one.
- The BSF got bindings from the PCF, and no NF asked for them.
- The NEF stored an application's traffic influence request in the UDR, where it stayed: the UDR told nobody, the PCF did not
  read it, and the SMF could choose a way for the traffic only when a session started.

**Decision.** How the messages look, directly and over the SCP, and what happens in each error case is in
[`docs/operations/sbi-communication.md`](../operations/sbi-communication.md).

- **An application's request changes the path of a running session** (TS 23.502 4.3.6). For one address the NEF asks the BSF
  for the PCF of the session and sends it the request (N5, N30). For a subscriber, a group or everybody it goes to the UDR,
  which tells the PCFs (N36). The PCF makes a rule, the SMF adds a UPF near the location as uplink classifier or takes it out.
- **The operator decides** what an application may move: `traffic_influence_policies` of the PCF, with data network, slice,
  locations, QoS and charging. Without an entry an application moves nothing.
- **The SCP forwards** (TS 29.500 6.10): to the target that the sender names (model C), or to one that it finds at the NRF for
  the sender (model D). `scp_base_url` of an NF switches it on; empty, the default, is direct.
- A request is given to a second instance only when the first cannot have received it.
- The BSF, UDR, PCF and SMF register their services with address and port at the NRF, so that others can find them.
- Notifications carry `3gpp-Sbi-Callback`.
- **The UPF waits for the packets under way before it reads a flow's final usage.** A packet that was matched and sent, but
  not counted when its flow was removed, was on no bill. The test found it: one packet of 48,000.

**Rejected alternatives.**

- Direct requests when the SCP does not answer: the operator chose that everything goes through it, and a request could be
  done twice.
- The NEF finds the PCF from its configuration, as for AsSessionWithQoS: wrong as soon as there are two PCFs.
- A default policy that lets every application move traffic: a third party would choose routes and rates in the network.
- Counting a packet before it is sent: a packet that could not be sent would be charged.

**Not done (disclosed).**

- Traffic influence: no notification to the application that the path changed (UP_PATH_CH); no validity in time or place
  (refused); application IDs, Ethernet and traffic data sets are not acted on. A request for a group reaches no session,
  because the SMF does not send the PCF the subscriber's groups. AsSessionWithQoS still uses the configured PCF.
- An idle phone is not woken; its path changes when it comes back. When the filter of a request changes, the flow is replaced
  and a few packets to the phone are lost: 4 to 12 of 6000 at 1000 a second, about 10 ms. Update 2026-12-25: ADR-0891's
  request for quota had made this 14 to 29 packets. The SMF now asks for it before it ends the old flow: 4 and 5 packets.
- Traffic for two locations at the same time in one session: the second one leaves at the central UPF. An IPv6 session that
  got its classifier when it was set up keeps it, empty, after the last rule ended.
- Another vendor's UPF without PDI optimisation (PDIU) gets only the local flows of the session's start.
- UDR: the filters of a GET for subscriptions are ignored, notifications go out one after another. The PCF's stored policy
  (GET) shows the influence rules of the session's start.
- SCP: see the limits in the page above. The main ones: no tokens for others, no chain of SCPs, and services of the NFs that
  register none (UDM, AUSF, AMF, CHF and others) are found only by address, not by delegation.
- Delegated discovery between containers needs certificates with the addresses, as ADR-0870. The SCP was tested with local
  processes and with all NFs in one container, not in the Compose lab and not on Kubernetes. Its speed was not measured.
- UERANSIM's gNB ignored a new uplink tunnel in PDU Session Resource Modify Request; the fork has it now (`306389f6`).

**Verified.** `scripts/test/influence-in-containers.sh`: UERANSIM's phone, 1000 packets a second each way, real NFs, two UPFs.
The request for the phone's address goes from the NEF over the BSF to the PCF, and the packets then leave at the UPF near the
gNB; it is changed and ended; then a request for everybody reaches the phone while it is idle. No packet lost or doubled,
except those above. The charging record equals what both servers saw, to the octet (49335064 octets over the SCP, 49333008
direct). The same with `indirect=1`: 196 requests went through the SCP, and the NEF had only the SCP's address for the BSF.

New tests: `InfluencePath` (`tests/integration/test_influence_over_scp.cpp`, real NRF, UDR, PCF, BSF, NEF and SCP, direct and
indirect), `IndirectCommunication` and `ScpRelay` (`tests/conformance/test_indirect_communication.cpp`), `UdrInfluence`,
`PcfInfluence` and `NefInfluence` (`tests/conformance/test_traffic_influence.cpp`),
`UpfSdf.APacketUnderWayIsInTheFinalReportOfItsFlow`.

The 950 conformance tests pass. Of the 1339 integration tests one failed, `BsfAuthorization`: it wanted a token for a
service that the BSF does not have, which the NRF now refuses; the test was changed and passes. Those that need Kafka or
rights that this machine does not give were skipped; the UPF's three datapath tests among them pass in a container.
The other twelve phone tests (`scripts/test/*-in-containers.sh`) pass too.

**Update 2026-12-25 (ADR-0890).** The main UPF's N3 tunnel is a Traffic Endpoint too, not only the one of the UPF near the
gNB.
