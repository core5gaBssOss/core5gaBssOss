## ADR-1107: Applications and machines send each other messages, by SMS, over device platforms and by cell broadcast

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step H of four that the user approved).

**Context.** A company with many devices sends its texts through one API of the SMS centre, its data through the platform of each manufacturer, and warnings by a third way. TS 23.554 has one service for all three, MSGin5G: an application names the recipient by a service ID and the network finds the way. TS 29.538 has its APIs.

**Decision.** Two new programs and a change in the SMS centre:

- **`nfs/msgin5g`, the server** (`MSGS_ASRegistration`, `MSGS_MSGDelivery`, `MSGS_TopiclistEvent`): applications register, send, and get answers and reports. A message goes to a device, an application, the members of a group of the SEAL server, whoever wants a topic, or everyone in an area. What cannot be delivered now is kept in Valkey and tried again, if its sender wants that, and goes at once when the application is back. A message that comes again with the same ID is delivered once.
- **`nfs/msggw`, the gateways** (`MSGG_L3GDelivery`, `MSGG_N3GDelivery`, `MSGG_BGDelivery`): an SMS through the SMS centre, a request to the platform of other devices, a cell broadcast through the CBCF. What a phone or device answers goes back to the application.
- **The SMS centre** has numbers of applications (`application_numbers`): SMS come from such a number, and an SMS to it goes to the application. It tells whether a phone has an SMS.
- **Price:** the application pays for each message that the server took (rating group 37). For one that fails at once the CHF gets a record with no units.

**Who may send as whom** is set by the operator and checked at every request: an application by its token or certificate, a device by the certificate of its gateway or platform. An application has a list of the kinds of recipient it may send to, so that a right to send SMS is none to broadcast.

**Rejected alternatives.**

- *One program.* The gateways talk to systems outside the core and the server does not. Other operators' gateways can be used with this server, and the other way round.
- *Three programs for the gateways.* They share the way back to the server, and each is small.
- *Charge each recipient of a group.* TS 32.254 charges the API call. An operator who wants it has the SMS and broadcasts themselves with their own prices.
- *Write the interface of MSGin5G clients from TS 23.554 alone.* Its messages are in TS 24.538, which has no OpenAPI file and is not among our documents.

**Limits.**

- No devices with an MSGin5G client (MSGin5G-1, CoAP). A device is known by the domain of its service ID, and there is no registration of single devices by the gateways.
- No aggregation, no cutting and joining of long messages: an SMS of more than 160 characters is refused. `latency` and `exGroupList` change nothing, and `priority` and the topic of a broadcast neither.
- TS 29.538 does not say which type an application gets at its `targetUri`. It is the type that the server got.
- The members of a group do not see that it was a message to a group; the schemas have one recipient.
- Our own interfaces, because 3GPP has none: between the gateway and device platforms, and between the gateway and the SMS centre.
- A broadcast is a public warning on the phones, since the CBCF has nothing else. No area is set as shipped.
- With charging mode IEC the CHF takes the price before the delivery is tried, and a message that then fails is not paid back.
- The server subscribes to no topics of other servers, and a report to a phone goes nowhere.

**Verified.** 2027-01-02: `msgin5g_tests` (11). `MessagesEndToEnd.AnApplicationReachesPhonesMetersAGroupAndAnArea` runs the real server, gateway, SEAL server and NRF over mTLS with OAuth2; the SMS centre, CBCF, device platform and CHF are the test. So an SMS through the real SMS centre to a phone is tested in its two halves only.
