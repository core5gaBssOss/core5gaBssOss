## ADR-0997: The VAE server sends messages to vehicles and serves ten of its APIs

**Date:** 2026-12-30. **Status:** Accepted. Goes into v0.5.0.

**Context.** Ten of the twelve APIs of TS 29.486 were missing (ADR-0978), because each ends at the vehicle and there was
no link to one. The user approved the procedures below on 2026-12-30, and to leave out the distribution of files (it
needs broadcast) and the zones for vulnerable road users (their notification does not say whether somebody entered or
left).

**Decision:** `nfs/vae` serves ten APIs of TS 29.486 V19.5.0 and the messages of TS 24.486 V19.0.0 that they need.

| API | Procedures of TS 23.286 |
|---|---|
| MessageDelivery | 9.4: to one vehicle or a group, also only to those in an area; from a vehicle to the application; reports both ways |
| DynamicGroup | 9.11: a group gets a ProSe Layer-2 Group ID, its leader reports who joins and leaves |
| ApplicationRequirement | 9.12: a service level for a vehicle or group, as QoS of the 5G core |
| PC5ProvisioningRequirement | 9.15: the operator's parameters for direct communication, for several networks |
| V2VConfigRequirement | 9.13: how a group or service casts messages, and who relays them |
| V2PApplicationRequirement | when vehicles and people on the road send and listen |
| SessionOrientedService | 9.19: a session with one vehicle, for remote driving: start, change, end |
| ServiceAndQoSControlInfo | 9.20: the network cannot keep the QoS, so the application hears a level of automation |

- **How a vehicle gets a message.** As a drone does (ADR-0996): it registers with the key of its SIM (AKMA) and listens
  itself, with that key. Here the specification gives it a `reception-uri`. Its port and path are used; its address must
  be the one the vehicle calls from, so nobody has messages sent to another. The setting `v2x_ues` says which V2X UE ID
  belongs to which SIM. Off as shipped (`vehicle_link`).
- **Reports.** The URI for a report ends with the ID of the delivery, and only the vehicles that got the message count. No
  report in 30 s is `FAIL`. For a group the result is `SUCCESS` when all have reported success.
- **QoS.** The server asks the NEF (`3gpp-as-session-with-qos`) with a QoS reference for each service level, in place of
  the SEAL server for network resources. Two parts were missing for that and are new:
  `qos_reference_policies` in `config/pcf.json`: the PCF makes a rule with the QoS that the operator has for the name that
  an application gives (before, a `qosReference` had no effect); and the NEF reports `FAILED_RESOURCES_ALLOCATION` when the
  PCF has authorised nothing.
- **Ending a session** needs the vehicle to agree: 503 when it does not, and the session goes on. A vehicle that is not
  registered any more needs no question.
- **Price.** Each request can be charged, as at the UAE server. The product is "connected vehicle services".

**What the specifications leave open or have wrong.**

- `V2X-groupcast/broadcast-configuration-info` is no XML name; the server writes `-` for `/`, as the schema does. The
  schema has `Sucess` as a value; both spellings are read.
- `reception-uri` is in the text of the registration, but in the schema only in the de-registration.
- TS 29.486 has a delay in milliseconds and an error rate, TS 24.486 microseconds and a percentage: both are converted.
- What an operator should do when two networks have different PC5 parameters is left to the implementation: the vehicle gets
  one set, for those of the wanted networks that the operator has it for.
- How the QoS becomes a level of automation is left open: the setting `levels_of_automation` says it. It is a suggestion to
  the application, which decides; it is **no** safety function.

**Limits.** Vehicles are simulated. A group's changes that need consent of its members (TS 24.486 6.8.3 to 6.8.5),
sessions that a vehicle starts, local service information, network monitoring by the vehicle and the switch between
modes of V2V are not there. A vehicle that is not registered misses its message; nothing is sent again. When neither the
PCF nor the network says anything in 5 s after the NEF took a request, the result is `SUCCESSFUL`: our PCF does not send
`SUCCESSFUL_RESOURCES_ALLOCATION`. A removed V2P schedule is not told to the vehicles, for there is no message for it.
One instance only.

**Rejected alternatives.** *An own QoS request to the PCF:* the NEF is the way for an application, and it charges and
checks it. *Accepting any reception URI:* the server would send documents to any host that a vehicle names. *A result
without waiting:* the application would hear `SUCCESSFUL` when the PCF had refused.

**Verified:** `vae_tests` 12 (9 new: two simulated vehicles that hold a SIM key, messages, groups, sessions, QoS and its
loss, `VaeServer.EachRequestIsCharged` with a stand-in for the CHF), `conformance_tests` 954, `uae_tests` 26,
`nef_charging_integration_tests` 8, `capif_integration_tests` 19, `ddnmf_tests` 14, `ees_tests` 11: all passed on 2026-12-30.
Not verified: a real vehicle, the effect of the QoS on a radio.
