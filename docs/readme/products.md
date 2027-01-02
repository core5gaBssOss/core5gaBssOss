[← README](../../README.md)

<h2 align="center">Commercial products the CHF/BSS model supports today</h2>

Product and tariff definitions are **TMF620 catalog data, not code** (principle P7): CHF's rating
engine reads `ratingGroup`, `validityTime`, `quotaHoldingTime` and the volume/time/unit quota
thresholds from a `ProductOfferingPrice`'s own `prodSpecCharValueUse` extension points, and grants
from its `unitOfMeasure`. So the shapes below are expressed by configuring offerings, not by
changing C++.

Stated at the honest level of detail — what is really expressible today, and what is not:

| Commercial product | Status | What backs it |
|---|---|---|
| **Slice- / UPF- / DNN-scoped bundle** (e.g. 10 GB on slice 1, 5 GB on slice 10, or an allowance tied to one UPF) | **Supported** | a `chargingScope` characteristic on the offering price constrains it by any attribute the N40 request carries — `sNSSAI`, `uPFID`, `dnnId`, `ratType`, `hPlmnId`, `servingCNPlmnId` and more (ADR-0303). An array means any-of, so one bundle can span several slices. Catalog data, so a new scoped product is not a code change. **All three protocols**: N40 scopes on the TS 32.291 request, Diameter Gy on every AVP the peer sent — by wire code (`Gy.avp.432`) and by real TS 32.299 name (`Gy.Rating-Group`), 613 names cross-checked four ways — and CAMEL/CAP on the InitialDP's own parameters (ADR-0346, ADR-0351). **CAP scoping is not yet exercised end-to-end** — unit-tested at the edges only, see ADR-0351 Update 2026-12-06 (ADR-0753, after v0.3.0): the SMF now sends the session's DNN and S-NSSAI to the CHF on N40 (`pDUSessionChargingInformation`); in v0.3.0 it sent neither, so DNN- and slice-scoped prices could not match on N40 traffic (found by the v0.3.0 qualification run). |
| **Data bundle** (e.g. 10 GB) | **Supported** | `unitOfMeasure` GB/MB → `GrantedUnit.totalVolume`, with real quota consumption tracking and re-authorization driven by UPF usage measurement over PFCP (ADR-0050); granted in parts of at most 512 MB, `max_volume_grant_megabytes` of the CHF (ADR-0970) |
| **Service-unit bundle** (e.g. N events/messages) | **Supported** | any non-GB/MB `unitOfMeasure` → `GrantedUnit.serviceSpecificUnits` |
| **Prepaid / real-time balance** | **Supported** | reserve-then-finalize against a TMF654 balance bucket; CHF refuses to record a reservation it could not make, so no traffic is served against money that was never held (ADR-0281). **Finalization is proportional to reported usage** (ADR-0297): a subscriber who uses 1 GB of a 5 GB reservation is charged for 1 GB, on both the HTTP `Nchf_ConvergedCharging` Release and the Diameter Gy CCR-T paths. Over-usage never debits more than was reserved. **Optional settlement on the sum of usage intervals** (ADR-0804, `usage_settlement_mode` = `sum_of_intervals`, paired with the SMF/UPF `since_last_report` of ADR-0803): the HTTP Release then settles on every Update's interval plus its own, kept per ChargingDataRef in Redis, with a retransmitted Update counted once; the default `release_figure` is unchanged. Gy CCR-T still settles on its own figure |
| **Tiered / fair-use throttling** | **Supported** | an operator maps a spending-limit status to an `authSessAmbr` change in `policy_counter_actions`, which PCF pushes to SMF (ADR-0286); SMF installs it as a real PFCP `CreateQer` with an MBR at establishment (ADR-0308), and **re-authorises it mid-session** when a spending limit is later crossed -- a changed `authSessAmbr` becomes an N4 `UpdateQer` (or `CreateQer` if the session had none) that UPF accepts (ADR-0328), so hitting a quota throttles a session already in progress rather than only a new one. The rate the UE is told in the NAS Accept and the rate UPF enforces come from one read of PCF's decision, so they cannot drift. An `authSessAmbr` this build cannot parse sends **no** QER and logs loudly, leaving the session unthrottled rather than throttled by a guessed value. The UPF holds both directions to that rate, downloads included, since [ADR-0846](../decisions/ADR-0846-the-upf-holds-a-session-to-its-uplink-and-downlink-session.md) (2026-12-22; before it, one uplink path only); measured in unit tests at 1, 10 and 100 Mbps, not yet with real traffic |
| **Voice + data bundle** | **Supported (monetary pooling)** | one offering price whose `ratingGroup` is an array covers several rating groups, so voice and data are a single product with one price, validity and lifecycle rather than two that drift apart (ADR-0309). Spend was always pooled — both debit the same balance bucket. **Not** pooled: a single *unit* allowance decremented by both ("10 GB usable as data or minutes"), which would need a minutes-to-octets conversion no specification defines. A CAP-charged call priced in SEC/MIN is billed for the seconds used (ADR-0304); one priced in GB still bills its whole grant. Voice usage through the whole core is being built (ADR-0745): an IMS PDU session whose voice flow has its own rating group; the PFCP SDF Filter IE and the PCF's voice PCC rule are done. The UPF part is in an open PR: the voice PDR shares the session's N3 tunnel, voice packets (IPv4) are classified by the PDR's SDF filter and counted and reported under their own URR, in their own QoS flow downlink; the voice QER's gate is enforced (a voice flow charged online with no units granted is dropped, fail closed), its bit rate is not enforced yet. Update 2026-12-06 (ADR-0745 voice phase 1, test kit): an IMS PDU session (DNN `ims`, pool 10.46.0.0/16) in the UERANSIM UE config, a LAB voice+data offering (RG 1 data per 100 MB, RG 2 voice media per 1 MB, `scripts/e2e-voice/seed-voice-data-offering.sh`), an RTP-like media generator (`tools/voice-rtp`, simulated G.711 media, no SIP/IMS signalling) and a pilot that counts CDRs per rating group (`scripts/e2e-voice/pilot.sh`); RG 2 CDRs need the SMF and UPF voice parts of ADR-0745. Per-call voice (ADR-0745 phase 2, open PR): an N5 AF session's media component becomes a PCC rule the SMF adds by a network-requested PDU session modification (N1 command, NGAP PDU Session Resource Modify, N4 SDF rules); stock UERANSIM cannot take part yet, so no call has been run end to end. Update 2026-12-06: UERANSIM is patched for that modification in the project's public AGPL-3.0 fork (ADR-0747, merged since); built, not yet run against the core. Update 2026-12-06 (ADR-0750): for a call added to a running IMS session (ADR-0745 phase 2) only the downlink voice octets are rated on the voice rating group; its uplink octets are rated on the session's rating group until Traffic Endpoints. Update 2026-12-06 (ADR-0752, after v0.3.0): the CHF now rates every price of an offering, not only the first, so the voice kit's offering with a separate RG 1 data price and RG 2 voice price charges both; in v0.3.0 only its first price was consulted, and the v0.3.0 qualification run used one price with `ratingGroup` `[1, 2]` instead. |
| **Roaming bundle** | **Partial — rating done, settlement not** | rating now distinguishes roaming from home traffic: a derived `roaming` attribute (`servingCNPlmnId != hPlmnId`) scopes an offering, so one roaming tariff covers every partner network rather than needing one offering per PLMN, and it composes with slice/DNN scopes (ADR-0305). Omitted rather than defaulted when the request carries no PLMN pair, so home traffic is never silently rated as roaming or the reverse. TMF651 `InterconnectAgreement` and `libs/tap3-core` (GSMA TD.57 TAP 3.12, 112 codec functions, both directions) exist; **TAP IN/OUT batch processing is not built yet** (C5 of ADR-0300), and RAP (TD.32) / NRTRDE (TD.35) would need those documents |
| **Time-based bundle** (e.g. 24-hour pass, per-minute voice) | **Supported** | a `unitOfMeasure` of SEC/MIN/HOUR/DAY produces a real `GrantedUnit.time` (ADR-0304), finalized proportionally against elapsed seconds. This one change also closed two disclosed deferred items it was the root cause of: CAP's `maxCallPeriodDuration` was always 0 because it derives from `grant->time`, and CAP could not charge proportionally because its report is in time while its grant was in volume. On 5G PDU sessions the SMF did not report `usedUnitContainer.time` before [ADR-0806](../decisions/ADR-0806-upf-measures-duration-and-the-smf-reports-usedunitcontainer.md) (open PR, stacked on ADR-0803): with it the UPF measures duration (DURAT, Inactivity Detection Time) and the SMF reports the seconds, so a per-minute voice bundle is drawn down; not yet run end to end |
| **Shared / family / group bundle** | **Supported** | a TMF654 `Bucket` with `isShared: true` whose `relatedParty` names its members: every member's usage reserves and debits against that one bucket, so a family genuinely draws down a single allowance (ADR-0307). No new resource and no schema change were needed — `isShared` and `relatedParty` are the standard's own fields and both columns already existed. An expired or suspended shared bucket is refused in the store rather than at each call site, and a subscriber never resolves to a bucket they are not a member of |
| **Postpaid billing / invoicing** | **Partial — bill generation done, delivery not** | real TS 32.298 BER-encoded CDRs land in Doris with retention and archival (ADR-0283), and `billing::run_bill` aggregates TMF678 `AppliedCustomerBillingRate` line items into a real `CustomerBill` with derived totals, marking items billed so a re-run cannot double-charge (ADR-0310). Line items are produced from real Release CDRs by `chf::cdrs_to_billing_items`, with the amount the session was settled at and its currency (ADR-0849), and the chain is covered end to end by `test_cdr_billing_chain.cpp`. **Still absent**: a bill-cycle scheduler, delivery, dunning and payment. Mixed-currency accounts and zero-activity bills omit the amount rather than stating a wrong or fabricated one |
| **Slice prices (S-NSSAI)** (e.g. low latency at one price, IoT at another) | **Supported** | the scope `sNSSAI` gives each slice its own price; one price can cover several slices, or one slice together with one data network ([ADR-0303](../decisions/archive/ADR-0303-attribute-based-rating-c7-and-the-mechanism-c1-c2-c5-are.md), [ADR-0968](../decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md)). The SMF sends the slice of every session. A slice without its own price pays the general price of the offering |
| **Enterprise shared bundle** (e.g. data, Wi-Fi data, calls, SMS, MMS, edge services, nearby discovery and API calls for a department) | **Supported for one level** | the employees of a department share one balance for every service that is charged; each department has its own, gets its own bill, and one bill can cover the whole company ([ADR-0307](../decisions/archive/ADR-0307-shared-family-group-buckets-the-standard-already-had-the.md), [ADR-0968](../decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md)). Money is shared, not a count of GB or minutes. **Not built:** a limit of the company above its departments, or of one employee inside a department; planned for v0.5.0 |
| **4G data** (e.g. 1 GB on 4G at its own price) | **Supported** | a P-GW charges over Diameter Gy (RFC 8506); a price with the scope `protocol` = `Gy` is for 4G only, so one offering has a 4G and a 5G price ([ADR-0967](../decisions/ADR-0967-every-product-of-the-readme-is-charged-and-checked-in-every.md)). Tested with a scripted P-GW, no 4G radio |
| **Wi-Fi data** (e.g. cheaper data at home on Wi-Fi) | **Supported** | a price with the scope `ratType` = `WLAN` or `TRUSTED_WLAN`; the SMF tells the CHF the access of each session ([ADR-0851](../decisions/ADR-0851-the-smf-tells-the-chf-the-networks-the-radio-and-the-upf-of.md)), phones come in through the N3IWF or the TNGF ([ADR-0887](../decisions/ADR-0887-our-own-n3iwf-and-tngf-in-c.md)) |
| **MMS** (e.g. 100 picture messages) | **Supported** | the MMSC charges sending, for each recipient, and fetching on N100 ([ADR-0926](../decisions/ADR-0926-the-mmsc-charges-sending-and-fetching-a-multimedia-message.md)) |
| **Edge services** (e.g. 1,000 discoveries for a provider) | **Supported** | the EES charges registration and discovery of edge applications on N49 ([ADR-0927](../decisions/ADR-0927-the-ees-registers-edge-application-servers-and-is-charged.md)); off as shipped (`edge_charging` in `config/ees.json`) |
| **Edge near you** (e.g. a game or a navigation service that always runs at the nearest edge site) | **Supported from v0.6.0** | the phone asks the ECS, which names the edge site that serves its place and has the application, and tells it when it moves to another ([ADR-1032](../decisions/ADR-1032-the-edge-configuration-server-and-the-rest-of-the-ees.md)). Paid by the provider at each discovery, as Edge services. Tested with a simulated phone and a simulated NEF |
| **Edge abroad** (e.g. a game that finds an edge site in the network of another operator) | **Supported from v0.6.0** | when no site here serves the phone, the ECS asks the partners of the operator's agreement, and a partner sees only the sites that the agreement shares ([ADR-1045](../decisions/ADR-1045-the-edge-configuration-server-works-with-partners-and-keeps.md)). Paid by the provider at each discovery, as Edge services, at the site that serves it. Tested with a simulated partner |
| **Team play** (e.g. all players of a match on one server) | **Supported from v0.6.0** | the ECS keeps one common server for a group and an application and refuses a second one ([ADR-1045](../decisions/ADR-1045-the-edge-configuration-server-works-with-partners-and-keeps.md)); a phone tells its edge site which server it chose and gets the one of its group ([ADR-1057](../decisions/ADR-1057-a-phone-tells-the-edge-server-which-application-server-it.md)); without an ECS, partner sites tell each other the server ([ADR-1076](../decisions/ADR-1076-edge-sites-tell-each-other-the-common-server-of-a-group.md)) |
| **Always the best server** (e.g. a game that changes to a new edge server while it runs) | **Supported from v0.6.0** | the EES tells the phone when a server comes, goes or changes and when the phone leaves its area; the news are free, the discovery is charged ([ADR-1056](../decisions/ADR-1056-a-phone-hears-of-changes-of-the-edge-servers-it-can-use.md)) |
| **Play on while you travel** (e.g. a cloud game or a video call of a train passenger that goes on at the next edge site) | **Supported from v0.6.0** | the phone or the server starts the move, the server hands over and the phone hears when it is done; each move, its report and a server's subscription can have a price for the provider ([ADR-1059](../decisions/ADR-1059-an-application-moves-to-another-edge-site-while-it-is-used.md)); the next server hears until when the phone is expected, and a server in the cloud which edge site it had ([ADR-1077](../decisions/ADR-1077-the-next-server-of-an-application-hears-the-details-of-its.md)) |
| **Edge that does not overload** (e.g. a cloud game at a stadium on match day that goes on at the next site when the first is full) | **Supported from v0.6.0** | the operator sets how many applications a data network takes; above it a share moves to other sites by itself; an application server can ask how loaded and how available a site is; not charged ([ADR-1078](../decisions/ADR-1078-edge-sites-tell-their-load-and-applications-leave-a-site.md)) |
| **Figures for application providers** (e.g. a car maker sees how fast the data of its cars is, and when its slice is busiest) | **Supported from v0.6.0** | an application server subscribes to the data rates of named phones, the load of its slice by the hour of the day, or the calls and failures of an API; each once, in a period, or when it changes; no delay figures; not charged ([ADR-1079](../decisions/ADR-1079-application-servers-hear-of-their-data-rates-their-slice.md)) |
| **Who travels together** (e.g. a coach company sees which of its trackers are on the same coach) | **Supported from v0.6.0** | a server that the operator has named hears which of 2 to 100 named phones travel together, never where they are; closed until the operator opens it; not charged ([ADR-1080](../decisions/ADR-1080-an-allowed-server-hears-which-phones-travel-together.md)) |
| **Follow my customer** (e.g. a delivery service that prepares an order when the customer comes near) | **Supported from v0.6.0** | an application server asks where a phone is or is told when it moves; only providers that the operator allows; each answer can have a price for the provider ([ADR-1061](../decisions/ADR-1061-an-application-server-may-ask-where-a-phone-is-when-the.md)) |
| **Game boost from the game itself** (e.g. a tournament that orders a better connection for its players) | **Supported from v0.6.0** | the application server at the edge site orders, changes and ends the quality; its provider pays for each order ([ADR-1062](../decisions/ADR-1062-an-application-server-orders-the-quality-of-a-phone-s.md)) |
| **Know your players** (e.g. a game company that hears which phones near its edge site have its game) | **Supported from v0.6.0** | only providers that the operator allows, and only about their own applications; the subscription and each message can have a price for the provider. The phone's owner is not asked for consent ([ADR-1074](../decisions/ADR-1074-an-application-server-hears-which-phones-have-an.md)) |
| **The short way to the server** (e.g. a video wall in a stadium whose pictures stay in the stadium) | **Supported from v0.6.0** | an application server asks that its phones' traffic goes to it at the edge site; only providers that the operator allows. The standard has no price for it at the edge site; the NEF can charge its calls, and the operator then pays as the edge site's owner ([ADR-1073](../decisions/ADR-1073-an-application-server-has-phones-led-to-it-at-its-edge-site.md)) |
| **Team groups** (e.g. a fire brigade whose dispatch application makes a group for each operation, and its phones and vehicles are one network) | **Supported from v0.6.0** | an application server makes, changes and ends groups of its own users, and can make each a 5G LAN; it reads profiles that the operator keeps, and hears when a group or a profile changes ([ADR-1089](../decisions/ADR-1089-seal-events-applications-hear-of-groups-and-profiles-and.md)). Each request can have a price for the application. Without the client on the phone ([ADR-1088](../decisions/ADR-1088-groups-and-profiles-of-vertical-applications-the-seal-server.md)) |
| **Fleet places** (e.g. a bus company whose dispatch application sees each bus, hears when one leaves its line, and asks later where it was) | **Supported from v0.6.0** | an application server hears where its own users are: at each new cell, each few minutes, or when one enters or leaves an area with a name of its own; it asks who is near a place, and where a user was in the last days. Only with the customer's consent, and the history is deleted when the customer takes it back. By cell, not by GPS ([ADR-1090](../decisions/ADR-1090-seal-places-applications-hear-where-their-users-are-who-is.md)). |
| **Team video and night data** (e.g. a bus company that orders clear video for the cameras of one line, and new maps for all its buses in the cheapest hours of the night) | **Supported from v0.6.0** | an application server orders a quality by its name for one user, several users or a whole group; who joins the group gets it and who leaves it loses it, without another order. It asks for a time for background data, and the network gives the cheapest hours, or the fastest ones for an agreed cost ([ADR-1091](../decisions/ADR-1091-seal-network-resources-quality-and-night-data-for-a-whole.md)). |
| **Speed watch** (e.g. a TV station that hears at once when the cameras of its team send slower than 5 Mbit/s) | **Supported from v0.6.0** | an application server watches the data rates and the volumes of users or of a whole group: each few minutes, when a value goes over or under a limit, or once. It can end after so many reports, after a time, or at a value ([ADR-1091](../decisions/ADR-1091-seal-network-resources-quality-and-night-data-for-a-whole.md)). |
| **Team keys** (e.g. a security company that brings its guards into the service itself, and gives each radio application the key of its guard) | **Supported from v0.6.0** | an application server names the users of its services without the operator, and leaves keys for a service, a user or a phone; only the servers of the same service get them, and they are stored encrypted ([ADR-1092](../decisions/ADR-1092-seal-identities-and-keys-applications-bring-their-users-and.md)). |
| **Broadcast group** (e.g. a radio station that books the group identities for its live programmes, a day at a time) | **Supported from v0.6.0** in part | an application gets identities of groups (TMGI) for a time, keeps them longer, or gives them back, and hears when their time is over; each request has its price. The sending itself comes in the next steps ([ADR-1094](../decisions/ADR-1094-mb-smf-group-identities-for-broadcast-and-multicast-services.md)). |
| **Broadcast session** (e.g. a television channel that books an evening of football for three towns, in a quality of the operator's list) | **Supported from v0.6.0** in part | an application says what is sent, where, when and with which quality; the PCF allows or refuses it; the application can change it and hears of its end; each request has its price. The sending itself comes in the next steps ([ADR-1095](../decisions/ADR-1095-mb-smf-broadcast-and-multicast-sessions-with-a-quality.md)). |
| **Broadcast on the air** (e.g. a radio station that pays for its programme only when the base stations of the town really send it) | **Supported from v0.6.0** in part | the base stations of the area are told what to send, with which quality; the application hears when its programme is on the air and when it is not any longer, and each such report has its price. A base station that refuses, is silent or comes back is asked again. The stream itself is the next product, "Broadcast data" ([ADR-1096](../decisions/ADR-1096-broadcasts-start-change-and-end-at-the-base-stations.md)). |
| **Broadcast data** (e.g. a television company that pays once for each gigabyte, whether one thousand or one million people watch) | **Supported from v0.6.0** in part | the UPF takes the stream once and sends it to each base station of the area; the company pays for what was sent, counted once, and a programme ends when its credit ends. Off as shipped (`mbs_charging` in `config/mbsmf.json`). Tested with scripted base stations, not with real phones ([ADR-1097](../decisions/ADR-1097-the-data-of-broadcasts-goes-to-the-base-stations-and-its.md)). |
| **Planned broadcast** (e.g. a newspaper that sends its evening edition to all phones of a town each day at six) | **Supported from v0.6.0** in part | the company plans its programme once, with its times, its area and its quality, and gives its files or its stream; the network starts and ends each broadcast by itself and tells the company what happens; each broadcast that goes on the air has its price, and the data has its own, "Broadcast data". Off as shipped (`broadcast_charging` in `config/mbsf.json`). Tested with scripted base stations, not with real phones ([ADR-1098](../decisions/ADR-1098-the-mbstf-takes-the-files-and-streams-of-a-provider-in-and.md), [ADR-1099](../decisions/ADR-1099-the-mbsf-plans-the-broadcasts-of-content-providers-and.md)). Companies outside the network plan through the NEF ([ADR-1101](../decisions/ADR-1101-companies-outside-plan-their-broadcasts-through-the-nef.md)). |
| **Live app inside a call** (e.g. a shop that shows a calling customer the waiting time and a button to order, while both talk) | **Supported from v0.6.0** in part | the company asks the network to put its application into a running call, for one phone or for both, or to start a call with it; the rights of the user decide, and the company hears when the phone took it; each application that came into a call has its price. Off as shipped (`exposure_charging` in `config/nef.json`, rights in the data of the user). The phone needs data channels in calls (3GPP Release 16 and later); it was tested with scripted phones, not with real ones ([ADR-1105](../decisions/ADR-1105-a-company-brings-its-application-into-a-call-or-starts-a.md), [ADR-1104](../decisions/ADR-1104-data-channels-of-calls-end-in-a-media-function-of-its-own.md)). |
| **Private SMS routing** (e.g. a politician, a judge or a bank's staff whom nobody can follow by asking the network where their number is) | **Supported from v0.6.0** | whoever wants to send such a customer an SMS learns only the address of the operator's SMS router, never the customer's identity in the network or the part of the network that serves them; the SMS goes through the router, and each one that the phone took has its price. The operator names the numbers in `sms_routing` of the UDM; off as shipped, because no number is listed. When the router fails the SMS waits, and nothing is told instead. Only for SMS centres on the 5G interfaces, not for the older ones (MAP, Diameter) ([ADR-1106](../decisions/ADR-1106-nobody-who-sends-an-sms-learns-where-a-private-customer-is.md)). |
| **Messages for machines** (e.g. a water company that tells a pump to close, its fitters by SMS that it did, and everyone at the harbour that the quay is flooded, all in one way) | **Supported from v0.6.0** | the company's application sends each message to one address of the network, and the network brings it to a phone by SMS, to another device through the platform it belongs to, to a group, to whoever asked for a topic, or to all phones in an area. Phones and devices answer, and the application learns what has arrived. What cannot arrive now is kept, if wanted. The application pays for each message that the network took, however many recipients it has. Set on the screens of the message server and gateway; the operator says whom an application may send to. Devices need a platform or a phone number: the MSGin5G client itself is not supported. A message to an area is shown as a public warning ([ADR-1107](../decisions/ADR-1107-applications-and-machines-send-each-other-messages-by-sms.md), [guide](../operations/messages-for-machines.md)). |
| **Calls from your app** (e.g. a restaurant whose system calls a guest when the table is ready, and the phone shows the table and a button to confirm) | **Supported from v0.6.0** | the company gives its application to the network once, and its system then calls a phone with one request. The phone opens the application in the call, the company hears whether the call was taken, and it can bring in more applications or end the call. It pays for each call that was taken and each application that came into one, not for calls that nobody took. The operator names the company on the screen of the MMTel enabler server, and the user needs the right to use the application. The calls have live data channels, not voice: connecting two people by voice from an app is not supported yet, and the phone must support IMS data channels ([ADR-1108](../decisions/ADR-1108-an-application-calls-a-phone-and-brings-itself-into-the.md)). |
| **Message to a group** (e.g. a power company that tells all meters of a town at once that cheap power starts now) | **Supported from v0.6.0** in part | the company gives the text, the area and the time; the network broadcasts it once for all devices there, repeats it for those that slept, and tells the company whether it went out; each request has its price, and the operator can charge the broadcast and its data on top. Off as shipped (`exposure_charging` in `config/nef.json`). Devices do not answer a broadcast, and it was tested with scripted base stations, not with real devices ([ADR-1103](../decisions/ADR-1103-a-message-of-a-company-goes-to-a-group-of-devices-by.md)). |
| **Company card on calls** (e.g. a bank whose name and logo appear when it calls a customer) | **Supported from v0.6.0** in part | the company gives its name, logo and more once, or the address of its card, and each phone that its numbers call gets it with the call; a phone cannot invent a card; each card that is set or changed has its price. Off as shipped (`exposure_charging` in `config/nef.json`). Cards are not signed yet, and it was tested with scripted phones, not with real ones ([ADR-1102](../decisions/ADR-1102-the-card-of-a-company-goes-on-the-calls-of-its-numbers.md)). |
| **Pay by how you call** (e.g. calls from the stadium cell or in HD video) | **Supported from v0.6.0** in part | the P-CSCF tells the CHF the cell, codec, or any other parameter of the phone's SIP messages, and a price can use it ([ADR-1047](../decisions/ADR-1047-a-price-can-ask-for-any-parameter-of-a-sip-message-of-a.md)). Tested up to the CHF's door; a real call at such a price is not tested yet |
| **Nearby discovery** (e.g. an app that finds friends close by) | **Supported** | the 5G DDNMF charges announcing, monitoring and matches on N48 ([ADR-0928](../decisions/ADR-0928-a-5g-ddnmf-lets-phones-find-each-other-nearby-and-charges.md)); off as shipped (`prose_charging` in `config/ddnmf.json`) |
| **API calls** (e.g. 1,000 calls for a partner) | **Supported** | the NEF charges the calls of an application ([ADR-0897](../decisions/ADR-0897-api-calls-through-the-nef-are-charged-at-the-chf.md)); off as shipped (`exposure_charging` in `config/nef.json`) |
| **Tracking of goods** (e.g. find and read the tags in a warehouse) | **Supported from v0.5.0** | the NEF charges each Ambient IoT request on its own rating group ([ADR-0981](../decisions/ADR-0981-ambient-iot-the-aiotf-takes-inventories-and-sends-commands.md)); set `rating_groups` in `exposure_charging` of `config/nef.json`. Tested with simulated tags and readers |
| **Drone services** (e.g. flight information for a drone operator, data on a slice of its own) | **Supported from v0.5.0** | the UAV flight assistance API of the NEF has its own price, and the slice scope gives the drone's data another. Tested with simulated drones |
| **Drone traffic management** (e.g. 200 requests of a drone operator: control modes, no-transmit zones, collision warnings, flight paths) | **Supported from v0.5.0** | the UAE server charges each request of a drone system at its own price ([ADR-0996](../decisions/ADR-0996-the-uae-server-sends-messages-to-drones-and-serves-all-its.md)); off as shipped (`exposure_charging` in `config/uae.json`). Tested with simulated drones |
| **Connected vehicle services** (e.g. 500 requests of a vehicle operator: messages to vehicles and groups, remote driving sessions, settings for vehicle to vehicle radio, guaranteed quality) | **Supported from v0.5.0** | the VAE server charges each request of a vehicle application at its own price ([ADR-0997](../decisions/ADR-0997-the-vae-server-sends-messages-to-vehicles-and-serves-ten-of.md)); off as shipped (`exposure_charging` in `config/vae.json`). Tested with simulated vehicles |
| **Vehicle services** (e.g. settings and data for a fleet) | **Supported from v0.5.0** | the service parameter API of the NEF, which sets the V2X policy of vehicles, has its own price, and so has data on the V2X slice. Tested with simulated vehicles |
| **Analytics** (e.g. 1,000 requests about the load of the network) | **Supported from v0.5.0** | the analytics API of the NEF has its own price; every kind of analytics costs the same |
| **Partner applications (CAPIF)** (e.g. 500 location requests for an app of a partner) | **Supported from v0.5.0** | the application is onboarded at the CAPIF core function, gets a token for the APIs it may use, and the NEF charges each call at its own price ([ADR-0994](../decisions/ADR-0994-the-nef-the-uae-server-the-vae-server-and-the-ees-are-api.md)); set `capif` and `rating_groups` in `config/nef.json` |
| **2G and 3G calls** (e.g. 0.08 EUR a minute on 2G) | **Supported from v0.5.0** | the exchange (MSC) asks the CHF over CAP before the call starts and reports how long it lasted; the CAMEL service key is the rating group. Tested with a simulated MSC ([ADR-0985](../decisions/ADR-0985-the-chf-speaks-cap-the-way-an-msc-does.md)) |
| **Drone operator package** (e.g. a drone or a fleet with one balance) | **Supported from v0.5.0** | flight information, traffic management, network forecasts, the control link on its slice and the video, each at its price ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Vehicle fleet package** (e.g. the cars of a company) | **Supported from v0.5.0** | settings, messages, vehicle data at home and abroad, internet for passengers and calls from the car ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Warehouse package** (e.g. tags, scanners and Wi-Fi of one site) | **Supported from v0.5.0** | requests for tags, RedCap scanners, Wi-Fi and the factory network, each at its price ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Partner package** (e.g. an application that uses five APIs) | **Supported from v0.5.0** | each API has its own price: quality, location, analytics, tags, vehicle settings ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Smart company** (e.g. people, drones, vehicles and tags on one bill) | **Supported from v0.5.0** | one balance pays for data, Wi-Fi, calls, drone requests, vehicle messages, tags and API calls ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Drone delivery** (e.g. 0.10 EUR for each minute of the control link) | **Supported from v0.5.0** | the link is charged by time on its slice, flight paths and parcel tags for each request ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Remote driving** (e.g. 0.20 EUR for each minute) | **Supported from v0.5.0** | time on the vehicle slice, and each request for a session or for quality ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Rescue team** (e.g. satellite, drone and vehicles together) | **Supported from v0.5.0** | satellite data, a low latency slice, drone requests and vehicle messages, one balance for the team ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Event pass** (e.g. one price for a day at a festival) | **Supported from v0.5.0** | the premium slice, nearby discovery and edge services cost nothing more ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Travel pass** (e.g. one price for a week abroad) | **Supported from v0.5.0** | data in every network abroad costs nothing more; at home the own product goes on ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |
| **Pocket money** (e.g. a child with a limit of 10 EUR) | **Supported from v0.5.0** | each person has a limit on the shared balance, for data, SMS, MMS, edge services, nearby discovery and API calls ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). Catalogue data; tested with requests of a script |

**Every product is tested in every load run** ([ADR-0967](../decisions/ADR-0967-every-product-of-the-readme-is-charged-and-checked-in-every.md)). The main traffic has the bundles of
[`bundles.json`](../../scripts/e2e-voice/bundles.json); [`product_round.py`](../../scripts/e2e-voice/product_round.py) orders, charges and bills every product, case by case, and compares
each charge with a price worked out by hand. CI fails when a row of the table above has no test. A pass by time, such as the 24-hour pass, is
charged for the time used, in proportion: one hour of a EUR 2.40 day costs EUR 0.10. A pass with one fixed price for the day is built for v0.5.0
([ADR-0986](../decisions/ADR-0986-a-product-for-a-time-is-bought-once-and-ends-by-itself.md)): it is bought next to the customer's own product and ends by itself.

**Shared balances pay for every service**, not only data, calls and SMS: Wi-Fi and 4G data, MMS, edge services, nearby discovery and API calls too, for a family and
for a department. In the cases named *shared* each family and each department has ten people, one for each service.

**All products and their tests.** Prices are test prices, not a rate card. Every bundle's customers also call by VoNR, VoLTE, 3G and 2G and send SMS; what a bundle
does not price is charged at the standard tariff.

| Bundle in the main traffic | Customers of 100,000 | Segment | LAB prices in EUR |
|---|---|---|---|
| Data 10 GB | 10,000 | consumer, prepaid | Data 10.00 per 10 GB |
| Combo voice, SMS and data | 12,000 | consumer, prepaid | Data 4.00 per 5 GB; VoNR 0.02 per minute; VoLTE 0.02 per minute; 3G call 0.02 per minute; 2G call 0.02 per minute; SMS 2.00 per 100 SMS |
| SMS 1000 | 4,000 | consumer, prepaid | SMS 10.00 per 1,000 SMS |
| 100 minutes | 6,000 | consumer, prepaid | VoNR 1.50 per 100 minutes; VoLTE 1.50 per 100 minutes; 3G call 1.50 per 100 minutes; 2G call 1.50 per 100 minutes |
| Family, one balance for four | 8,000 | consumer, prepaid | Data 15.00 per 20 GB |
| Data with speed steps | 10,000 | consumer, prepaid | Data 1.00 per 100 MB |
| Business Combo | 16,000 | enterprise, postpaid | Data 0.80 per GB; VoNR 0.01 per minute; VoLTE 0.01 per minute; 3G call 0.01 per minute; 2G call 0.01 per minute; SMS 1.00 per 100 SMS |
| Business shared, one balance for ten | 20,000 | enterprise, prepaid | Data 50.00 per 100 GB; VoNR 10.00 per 1,000 minutes; VoLTE 10.00 per 1,000 minutes; 3G call 10.00 per 1,000 minutes; 2G call 10.00 per 1,000 minutes; SMS 15.00 per 1,000 SMS |
| Business slice 1-000001 | 7,000 | enterprise, postpaid | Data on the slice 1.20 per GB |
| Business with roaming | 7,000 | enterprise, postpaid | Data at home 0.90 per GB; Data abroad 2.00 per 100 MB |

The product round has 107 cases, each for 100 consumers and 100 enterprise customers: 21,400 customers. From v0.5.0 it has 144: tracking of goods, drones, vehicles, analytics, 2G and 3G calls, a day pass with one price, the limits of a company, speed steps, partner applications, drone traffic management and connected vehicle services are new (cases 108 to 144).
With the packages, the passes and the limits of [ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md) it has 250 (cases 145 to 250), which divide 100,000 customers evenly: 200 consumers and 200 enterprise customers each.
From v0.6.0 it has 298: the groups of an application (cases 251 to 253), the places of a fleet (cases 254 to 256), quality and night data for a group (cases 257 to 259), the watch of data rates (cases 260 to 262), the keys of a team (cases 263 to 265), the identities of broadcast groups (cases 266 to 268), broadcast sessions (cases 269 to 271), broadcasts on the air (cases 272 to 274), the data of a broadcast, paid by its provider (cases 275 to 277), planned broadcasts (cases 278 to 280), the cards of companies (cases 281 to 283), messages to groups (cases 284 to 286), live apps inside calls (cases 287 to 289), private SMS (cases 290 to 292), messages for machines (cases 293 to 295), and calls from an app (cases 296 to 298) are new.

| # | Offering | Case | Consumer pays (EUR) | Enterprise pays (EUR) |
|---|---|---|---|---|
| 1 | 24-hour pass | 1 minute | 0.001667 | 0.000833 |
| 2 | 24-hour pass | 1 hour | 0.1 | 0.05 |
| 3 | 24-hour pass | 12 hours | 1.2 | 0.6 |
| 4 | 24-hour pass | 24 hours | 2.4 | 1.2 |
| 5 | 1-hour pass | 15 minutes | 0.15 | 0.075 |
| 6 | 1-hour pass | 60 minutes | 0.6 | 0.3 |
| 7 | 7-day pass | 1 day | 2 | 1 |
| 8 | 7-day pass | 7 days | 14 | 7 |
| 9 | Data 10 GB | 1 MB | 0.001 | 0.0005 |
| 10 | Data 10 GB | 500 MB | 0.5 | 0.25 |
| 11 | Data 10 GB | 5 GB | 5 | 2.5 |
| 12 | Data 10 GB | all 10 GB | 10 | 5 |
| 13 | Data 100 MB | 1 MB | 0.01 | 0.005 |
| 14 | Data 100 MB | 50 MB | 0.5 | 0.25 |
| 15 | Data 100 MB | all 100 MB | 1 | 0.5 |
| 16 | price per data network | internet, 500 MB | 1 | 0.5 |
| 17 | price per data network | voice network, 500 MB | 0.5 | 0.25 |
| 18 | price per data network | office, 500 MB | 0.2 | 0.1 |
| 19 | price per data network | factory, 500 MB | 0.2 | 0.1 |
| 20 | price per data network | another network, 500 MB | 2 | 1 |
| 21 | price per UPF | UPF A, 500 MB | 0.5 | 0.25 |
| 22 | price per UPF | UPF B, 500 MB | 1 | 0.5 |
| 23 | price per UPF | another UPF, 500 MB | 3 | 1.5 |
| 24 | price per slice | broadband 1-000001, 500 MB | 1 | 0.5 |
| 25 | price per slice | premium broadband 1-000002, 500 MB | 1.5 | 0.75 |
| 26 | price per slice | low latency 2, 500 MB | 5 | 2.5 |
| 27 | price per slice | IoT 3, 500 MB | 0.2 | 0.1 |
| 28 | price per slice | vehicles 4, 500 MB | 3 | 1.5 |
| 29 | price per slice | machines 5, 500 MB | 4 | 2 |
| 30 | price per slice | operator's own 128, 500 MB | 2.5 | 1.25 |
| 31 | price per slice | another slice 1-000003, 500 MB | 2 | 1 |
| 32 | two slices, one price | first slice 1-000001, 500 MB | 0.6 | 0.3 |
| 33 | two slices, one price | second slice 1-000002, 500 MB | 0.6 | 0.3 |
| 34 | two slices, one price | outside both, 500 MB | 1.5 | 0.75 |
| 35 | slice and data network | company slice and office, 500 MB | 0.4 | 0.2 |
| 36 | slice and data network | company slice, internet, 500 MB | 1.2 | 0.6 |
| 37 | slice and data network | another slice, office, 500 MB | 1.2 | 0.6 |
| 38 | slice and data network | another slice, internet, 500 MB | 1.2 | 0.6 |
| 39 | calls on a slice | voice slice, 10 minutes | 0.1 | 0.05 |
| 40 | calls on a slice | another slice, 10 minutes | 0.3 | 0.15 |
| 41 | price per access | Wi-Fi, 500 MB | 0.2 | 0.1 |
| 42 | price per access | trusted Wi-Fi, 500 MB | 0.3 | 0.15 |
| 43 | price per access | 4G radio, 500 MB | 0.6 | 0.3 |
| 44 | price per access | RedCap device, 500 MB | 0.4 | 0.2 |
| 45 | price per access | fixed line, 500 MB | 0.1 | 0.05 |
| 46 | price per access | satellite, low orbit, 50 MB | 1 | 0.5 |
| 47 | price per access | satellite, high orbit, 50 MB | 1 | 0.5 |
| 48 | price per access | 5G radio, 500 MB | 1 | 0.5 |
| 49 | roaming | at home, 500 MB | 0.5 | 0.25 |
| 50 | roaming | partner network, 500 MB | 2.5 | 1.25 |
| 51 | roaming | partner network on Wi-Fi, 500 MB | 1.5 | 0.75 |
| 52 | roaming | another network abroad, 50 MB | 1 | 0.5 |
| 53 | roaming | another network abroad on Wi-Fi, 50 MB | 1 | 0.5 |
| 54 | calls | VoNR, 10 seconds | 0.01 | 0.005 |
| 55 | calls | VoNR, 1 minute | 0.06 | 0.03 |
| 56 | calls | VoNR, 10 minutes | 0.6 | 0.3 |
| 57 | calls | VoNR, 1 hour | 3.6 | 1.8 |
| 58 | calls | VoLTE, 10 seconds | 0.005 | 0.0025 |
| 59 | calls | VoLTE, 1 minute | 0.03 | 0.015 |
| 60 | calls | VoLTE, 10 minutes | 0.3 | 0.15 |
| 61 | calls | VoLTE, 1 hour | 1.8 | 0.9 |
| 62 | data, minutes and SMS as one | 1 GB of data | 2 | 1 |
| 63 | data, minutes and SMS as one | 10 minutes | 0.12 | 0.06 |
| 64 | data, minutes and SMS as one | 100 minutes | 1.2 | 0.6 |
| 65 | data, minutes and SMS as one | 50 SMS | 0.1 | 0.05 |
| 66 | SMS 100 | 1 SMS | 0.04 | 0.02 |
| 67 | SMS 100 | 3 SMS | 0.12 | 0.06 |
| 68 | SMS 100 | 10 SMS | 0.4 | 0.2 |
| 69 | SMS 100 | all 100 SMS | 4 | 2 |
| 70 | MMS 100 | 1 phone | 0.06 | 0.03 |
| 71 | MMS 100 | 3 phones | 0.18 | 0.09 |
| 72 | MMS 100 | 20 phones | 1.2 | 0.6 |
| 73 | MMS 100 | all 100 | 6 | 3 |
| 74 | edge services | 1 request | 0.02 | 0.01 |
| 75 | edge services | 10 requests | 0.2 | 0.1 |
| 76 | edge services | all 1,000 requests | 20 | 10 |
| 77 | nearby discovery | 1 match | 0.02 | 0.01 |
| 78 | nearby discovery | 10 matches | 0.2 | 0.1 |
| 79 | nearby discovery | all 100 matches | 2 | 1 |
| 80 | API calls | 1 call | 0.004 | 0.002 |
| 81 | API calls | 100 calls | 0.4 | 0.2 |
| 82 | API calls | all 1,000 calls | 4 | 2 |
| 83 | 4G data | 4G, 1 MB | 0.003 | 0.0015 |
| 84 | 4G data | 4G, 500 MB in two reports | 1.5 | 0.75 |
| 85 | 4G data | 4G, 1 GB in four reports | 3 | 1.5 |
| 86 | 4G data | 4G, company access point, 500 MB | 0.5 | 0.25 |
| 87 | 4G data | the same offering on 5G, 500 MB | 4.5 | 2.25 |
| 88 | all services | 5G data, 500 MB | 0.4 | 0.2 |
| 89 | all services | Wi-Fi data, 500 MB | 0.1 | 0.05 |
| 90 | all services | 4G data, 500 MB | 0.3 | 0.15 |
| 91 | all services | VoNR, 10 minutes | 0.2 | 0.1 |
| 92 | all services | VoLTE, 10 minutes | 0.1 | 0.05 |
| 93 | all services | 2 SMS | 0.06 | 0.03 |
| 94 | all services | 1 MMS | 0.08 | 0.04 |
| 95 | all services | 1 edge request | 0.02 | 0.01 |
| 96 | all services | 1 nearby match | 0.04 | 0.02 |
| 97 | all services | 1 API call | 0.01 | 0.005 |
| 98 | all services | shared: 5G data, 500 MB | 0.4 | 0.2 |
| 99 | all services | shared: Wi-Fi data, 500 MB | 0.1 | 0.05 |
| 100 | all services | shared: 4G data, 500 MB | 0.3 | 0.15 |
| 101 | all services | shared: VoNR, 10 minutes | 0.2 | 0.1 |
| 102 | all services | shared: VoLTE, 10 minutes | 0.1 | 0.05 |
| 103 | all services | shared: 2 SMS | 0.06 | 0.03 |
| 104 | all services | shared: 1 MMS | 0.08 | 0.04 |
| 105 | all services | shared: 1 edge request | 0.02 | 0.01 |
| 106 | all services | shared: 1 nearby match | 0.04 | 0.02 |
| 107 | all services | shared: 1 API call | 0.01 | 0.005 |
| 108 | tracking of goods | 1 request | 0.05 | 0.025 |
| 109 | tracking of goods | 10 requests | 0.5 | 0.25 |
| 110 | tracking of goods | all 100 requests | 5 | 2.5 |
| 111 | drone services | 1 request | 0.1 | 0.05 |
| 112 | drone services | all 100 requests | 10 | 5 |
| 113 | drone services | data of a drone, 500 MB | 2 | 1 |
| 114 | vehicle services | 1 request | 0.08 | 0.04 |
| 115 | vehicle services | all 100 requests | 8 | 4 |
| 116 | vehicle services | data of a vehicle, 500 MB | 1.5 | 0.75 |
| 117 | analytics | 1 request | 0.05 | 0.025 |
| 118 | analytics | 20 requests | 1 | 0.5 |
| 119 | analytics | all 1,000 requests | 50 | 25 |
| 120 | 2G and 3G calls | 2G, 1 minute | 0.08 | 0.04 |
| 121 | 2G and 3G calls | 2G, 10 minutes | 0.8 | 0.4 |
| 122 | 2G and 3G calls | 3G, 1 minute | 0.05 | 0.025 |
| 123 | 2G and 3G calls | 3G, 10 minutes | 0.5 | 0.25 |
| 124 | day pass, one price | 1 MB | 3 | 1.5 |
| 125 | day pass, one price | 10 GB | 3 | 1.5 |
| 126 | company limits | within the limit of the company | 0.5 | 0.25 |
| 127 | company limits | over the limit of the company | 0 | 0 |
| 128 | company limits | within the limit of the department | 0.5 | 0.25 |
| 129 | company limits | over the limit of the department | 0 | 0 |
| 130 | company limits | within the limit of the employee | 0.5 | 0.25 |
| 131 | company limits | over the limit of the employee | 0 | 0 |
| 132 | speed steps | 1 GB | 10 | 5 |
| 133 | speed steps | 2 GB | 20 | 10 |
| 134 | speed steps | 4 GB | 40 | 20 |
| 135 | speed steps | 6 GB | 60 | 30 |
| 136 | partner applications | 1 call | 0.03 | 0.015 |
| 137 | partner applications | 50 calls | 1.5 | 0.75 |
| 138 | partner applications | all 500 calls | 15 | 7.5 |
| 139 | drone traffic management | 1 request | 0.12 | 0.06 |
| 140 | drone traffic management | 20 requests | 2.4 | 1.2 |
| 141 | drone traffic management | all 200 requests | 24 | 12 |
| 142 | connected vehicle services | 1 request | 0.04 | 0.02 |
| 143 | connected vehicle services | 50 requests | 2 | 1 |
| 144 | connected vehicle services | all 500 requests | 20 | 10 |
| 145 | drone operator package | 10 flight information requests | 0.8 | 0.4 |
| 146 | drone operator package | 10 traffic requests | 1 | 0.5 |
| 147 | drone operator package | 5 network forecasts | 0.2 | 0.1 |
| 148 | drone operator package | control link, 100 MB | 0.6 | 0.3 |
| 149 | drone operator package | video, 2 GB | 3 | 1.5 |
| 150 | drone operator package | shared: 10 flight information requests | 0.8 | 0.4 |
| 151 | drone operator package | shared: 10 traffic requests | 1 | 0.5 |
| 152 | drone operator package | shared: 5 network forecasts | 0.2 | 0.1 |
| 153 | drone operator package | shared: control link, 100 MB | 0.6 | 0.3 |
| 154 | drone operator package | shared: video, 2 GB | 3 | 1.5 |
| 155 | vehicle fleet package | 10 settings | 0.5 | 0.25 |
| 156 | vehicle fleet package | 100 messages | 3 | 1.5 |
| 157 | vehicle fleet package | vehicle data, 500 MB | 2 | 1 |
| 158 | vehicle fleet package | vehicle data abroad, 50 MB | 0.5 | 0.25 |
| 159 | vehicle fleet package | internet for passengers, 2 GB | 2 | 1 |
| 160 | vehicle fleet package | call from the car, 10 minutes | 0.5 | 0.25 |
| 161 | vehicle fleet package | shared: 10 settings | 0.5 | 0.25 |
| 162 | vehicle fleet package | shared: 100 messages | 3 | 1.5 |
| 163 | vehicle fleet package | shared: vehicle data, 500 MB | 2 | 1 |
| 164 | vehicle fleet package | shared: vehicle data abroad, 50 MB | 0.5 | 0.25 |
| 165 | vehicle fleet package | shared: internet for passengers, 2 GB | 2 | 1 |
| 166 | vehicle fleet package | shared: call from the car, 10 minutes | 0.5 | 0.25 |
| 167 | warehouse package | 100 tag requests | 3 | 1.5 |
| 168 | warehouse package | scanner, 100 MB | 0.1 | 0.05 |
| 169 | warehouse package | Wi-Fi, 1 GB | 0.3 | 0.15 |
| 170 | warehouse package | factory network, 500 MB | 0.25 | 0.125 |
| 171 | warehouse package | other data, 100 MB | 0.2 | 0.1 |
| 172 | warehouse package | shared: 100 tag requests | 3 | 1.5 |
| 173 | warehouse package | shared: scanner, 100 MB | 0.1 | 0.05 |
| 174 | warehouse package | shared: Wi-Fi, 1 GB | 0.3 | 0.15 |
| 175 | warehouse package | shared: factory network, 500 MB | 0.25 | 0.125 |
| 176 | warehouse package | shared: other data, 100 MB | 0.2 | 0.1 |
| 177 | partner package, a price for each API | 10 calls, quality | 0.3 | 0.15 |
| 178 | partner package, a price for each API | 10 calls, location | 0.5 | 0.25 |
| 179 | partner package, a price for each API | 10 calls, analytics | 0.2 | 0.1 |
| 180 | partner package, a price for each API | 10 calls, tags | 0.4 | 0.2 |
| 181 | partner package, a price for each API | 10 calls, vehicle settings | 0.6 | 0.3 |
| 182 | 7-day pass, one price | 1 MB | 10 | 5 |
| 183 | 7-day pass, one price | 5 GB | 10 | 5 |
| 184 | 30-day pass, one price | 1 MB | 30 | 15 |
| 185 | 30-day pass, one price | 5 GB | 30 | 15 |
| 186 | drone day pass, one price | 20 requests | 8 | 4 |
| 187 | drone day pass, one price | control link, 1 GB | 8 | 4 |
| 188 | drone day pass, one price | not in the pass: other data, 500 MB | 8.5 | 4.25 |
| 189 | drone services | 10 requests | 1 | 0.5 |
| 190 | vehicle services | 10 requests | 0.8 | 0.4 |
| 191 | analytics | 100 requests | 5 | 2.5 |
| 192 | partner applications | 10 calls | 0.3 | 0.15 |
| 193 | 2G and 3G calls | 2G, 10 seconds | 0.013333 | 0.006667 |
| 194 | 2G and 3G calls | 3G, 1 hour | 3 | 1.5 |
| 195 | company limits | 5 drone requests within the limit of the company | 0.5 | 0.25 |
| 196 | company limits | 20 drone requests over the limit of the company | 0 | 0 |
| 197 | company limits | 10 vehicle messages within the limit of the department | 0.5 | 0.25 |
| 198 | company limits | 40 vehicle messages over the limit of the department | 0 | 0 |
| 199 | company limits | 25 tag requests within the limit of the employee | 0.5 | 0.25 |
| 200 | company limits | 100 tag requests over the limit of the employee | 0 | 0 |
| 201 | smart company | employee, data, 500 MB | 0.4 | 0.2 |
| 202 | smart company | employee, Wi-Fi, 1 GB | 0.2 | 0.1 |
| 203 | smart company | employee, call, 10 minutes | 0.2 | 0.1 |
| 204 | smart company | drone, 10 requests | 0.9 | 0.45 |
| 205 | smart company | vehicle, 20 messages | 0.5 | 0.25 |
| 206 | smart company | tags, 50 requests | 1 | 0.5 |
| 207 | smart company | application, 20 calls | 0.2 | 0.1 |
| 208 | smart company | shared: employee, data, 500 MB | 0.4 | 0.2 |
| 209 | smart company | shared: employee, Wi-Fi, 1 GB | 0.2 | 0.1 |
| 210 | smart company | shared: employee, call, 10 minutes | 0.2 | 0.1 |
| 211 | smart company | shared: drone, 10 requests | 0.9 | 0.45 |
| 212 | smart company | shared: vehicle, 20 messages | 0.5 | 0.25 |
| 213 | smart company | shared: tags, 50 requests | 1 | 0.5 |
| 214 | smart company | shared: application, 20 calls | 0.2 | 0.1 |
| 215 | drone delivery | control link, 30 minutes | 3 | 1.5 |
| 216 | drone delivery | 4 flight path requests | 0.6 | 0.3 |
| 217 | drone delivery | 10 parcel tags | 0.2 | 0.1 |
| 218 | drone delivery | shared: control link, 30 minutes | 3 | 1.5 |
| 219 | drone delivery | shared: 4 flight path requests | 0.6 | 0.3 |
| 220 | drone delivery | shared: 10 parcel tags | 0.2 | 0.1 |
| 221 | remote driving | driving, 10 minutes | 2 | 1 |
| 222 | remote driving | 2 session requests | 0.4 | 0.2 |
| 223 | remote driving | 1 quality request | 0.1 | 0.05 |
| 224 | remote driving | shared: driving, 10 minutes | 2 | 1 |
| 225 | remote driving | shared: 2 session requests | 0.4 | 0.2 |
| 226 | remote driving | shared: 1 quality request | 0.1 | 0.05 |
| 227 | rescue team | satellite, 100 MB | 0.8 | 0.4 |
| 228 | rescue team | drone video, low latency, 200 MB | 1 | 0.5 |
| 229 | rescue team | 10 drone requests | 0.5 | 0.25 |
| 230 | rescue team | 50 vehicle messages | 0.5 | 0.25 |
| 231 | rescue team | shared: satellite, 100 MB | 0.8 | 0.4 |
| 232 | rescue team | shared: drone video, low latency, 200 MB | 1 | 0.5 |
| 233 | rescue team | shared: 10 drone requests | 0.5 | 0.25 |
| 234 | rescue team | shared: 50 vehicle messages | 0.5 | 0.25 |
| 235 | event pass, one price | premium slice, 5 GB | 6 | 3 |
| 236 | event pass, one price | 10 nearby matches | 6 | 3 |
| 237 | event pass, one price | 20 edge requests | 6 | 3 |
| 238 | travel pass, one price | abroad, 2 GB | 15 | 7.5 |
| 239 | travel pass, one price | another network abroad, 500 MB | 15 | 7.5 |
| 240 | travel pass, one price | not in the pass: at home, 500 MB | 15.5 | 7.75 |
| 241 | company limits | 10 SMS within the limit of the employee | 0.5 | 0.25 |
| 242 | company limits | 50 SMS over the limit of the employee | 0 | 0 |
| 243 | company limits | 5 MMS within the limit of the employee | 0.5 | 0.25 |
| 244 | company limits | 20 MMS over the limit of the employee | 0 | 0 |
| 245 | company limits | 25 edge requests within the limit of the employee | 0.5 | 0.25 |
| 246 | company limits | 100 edge requests over the limit of the employee | 0 | 0 |
| 247 | company limits | 10 nearby matches within the limit of the employee | 0.4 | 0.2 |
| 248 | company limits | 50 nearby matches over the limit of the employee | 0 | 0 |
| 249 | company limits | 50 API calls within the limit of the employee | 0.5 | 0.25 |
| 250 | company limits | 200 API calls over the limit of the employee | 0 | 0 |
| 251 | team groups | 1 request | 0.03 | 0.015 |
| 252 | team groups | 20 requests | 0.6 | 0.3 |
| 253 | team groups | all 200 requests | 6 | 3 |
| 254 | fleet places | 1 report | 0.02 | 0.01 |
| 255 | fleet places | 50 reports | 1 | 0.5 |
| 256 | fleet places | all 500 reports | 10 | 5 |
| 257 | team video and night data | 1 request | 0.3 | 0.15 |
| 258 | team video and night data | 10 requests | 3 | 1.5 |
| 259 | team video and night data | all 50 requests | 15 | 7.5 |
| 260 | speed watch | 1 report | 0.02 | 0.01 |
| 261 | speed watch | 30 reports | 0.6 | 0.3 |
| 262 | speed watch | all 300 reports | 6 | 3 |
| 263 | team keys | 1 request | 0.04 | 0.02 |
| 264 | team keys | 10 requests | 0.4 | 0.2 |
| 265 | team keys | all 100 requests | 4 | 2 |
| 266 | broadcast group | 1 request | 0.1 | 0.05 |
| 267 | broadcast group | 10 requests | 1 | 0.5 |
| 268 | broadcast group | all 100 requests | 10 | 5 |
| 269 | broadcast session | 1 request | 0.5 | 0.25 |
| 270 | broadcast session | 10 requests | 5 | 2.5 |
| 271 | broadcast session | all 100 requests | 50 | 25 |
| 272 | broadcast on the air | 1 report | 1 | 0.5 |
| 273 | broadcast on the air | 10 reports | 10 | 5 |
| 274 | broadcast on the air | all 50 reports | 50 | 25 |
| 275 | broadcast data | 50 MB | 1 | 0.5 |
| 276 | broadcast data | 500 MB | 10 | 5 |
| 277 | broadcast data | 2 GB | 40 | 20 |
| 278 | planned broadcast | 1 broadcast | 5 | 2.5 |
| 279 | planned broadcast | 5 broadcasts | 25 | 12.5 |
| 280 | planned broadcast | all 20 broadcasts | 100 | 50 |
| 281 | company card | 1 card | 10 | 5 |
| 282 | company card | 5 cards | 50 | 25 |
| 283 | company card | all 20 cards | 200 | 100 |
| 284 | group message | 1 message | 2 | 1 |
| 285 | group message | 10 messages | 20 | 10 |
| 286 | group message | all 50 messages | 100 | 50 |
| 287 | live app | 1 app in a call | 0.5 | 0.25 |
| 288 | live app | 20 apps in calls | 10 | 5 |
| 289 | live app | all 100 apps in calls | 50 | 25 |
| 290 | private SMS | 1 private SMS | 0.01 | 0.005 |
| 291 | private SMS | 20 private SMS | 0.2 | 0.1 |
| 292 | private SMS | all 100 private SMS | 1 | 0.5 |
| 293 | machine message | 1 message | 0.02 | 0.01 |
| 294 | machine message | 20 messages | 0.4 | 0.2 |
| 295 | machine message | all 100 messages | 2 | 1 |
| 296 | app call | 1 call | 0.2 | 0.1 |
| 297 | app call | 10 calls | 2 | 1 |
| 298 | app call | all 100 calls | 20 | 10 |

**53 products that are not common**, from "Ask-me money" (a person earns when an application asks about them) to "Bill you can check": the list with the rule of each is in [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md). Their charging works and is tested
with [`ideas-in-containers.sh`](../../scripts/test/ideas-in-containers.sh), each for a consumer and an enterprise ([ADR-1001](../decisions/ADR-1001-the-person-whom-a-request-is-about-gets-a-share-of-its-price.md),
[ADR-1002](../decisions/ADR-1002-a-purse-pays-for-a-purpose-and-gives-back-the-rest.md), [ADR-1003](../decisions/ADR-1003-prices-that-depend-on-what-is-true-in-the-network.md)). For 21 of them a network function tells the CHF what happens, such as "the quality is missed" ([ADR-1004](../decisions/ADR-1004-network-functions-tell-the-chf-what-prices-depend-on.md)). For 9 more only the test tells it, such as "the driver steers".

**55 packages of several services for one price** ([ADR-1006](../decisions/ADR-1006-a-product-includes-amounts-that-run-out.md)): for people
and families, drones, vehicles, IoT, medicine (URLLC), industry and companies, 43 of them shared. Their amounts run out and start again after
30 days. The list is in [`PRODUCT_PACKAGES.md`](../PRODUCT_PACKAGES.md); [`packages-in-containers.sh`](../../scripts/test/packages-in-containers.sh)
tests every amount to its last unit and beyond.

**Patterns of use** ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)): beside one charge for each customer, [`usage_patterns.py`](../../scripts/e2e-voice/usage_patterns.py) tries a whole day on one bill, random use against a model, each request sent twice,
a balance used to the last cent, ten people at once on one balance or one limit, a changed product, a pause, and a CHF that is killed while sessions are open.

**The test of each release** ([ADR-0968](../decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md)): first 100,000 customers, 50,000 consumer and 50,000 enterprise, with 2 million CDRs, and at least 100 product cases for 100 consumers and 100 enterprise customers each. No release is published
without it. Then, if there is time before the next release, 8 million more, 10 million in all. From v0.5.0 every one of the 100,000 customers
belongs to a test case, and each case has the same number of consumers, enterprise customers and CDRs ([ADR-0969](../decisions/ADR-0969-from-v0-5-0-the-test-cases-and-the-cdrs-are-spread-equally.md)). The run of v0.4.0 began before this rule, with 80,000 consumer
and 20,000 enterprise customers.

**New products of each release.** Every release adds the products that its new functions make possible:

| Release | New products | What makes them possible |
|---|---|---|
| v0.4.0 | Data with speed steps of 100, 10 and 1 Mbps | [ADR-0855](../decisions/ADR-0855-speed-levels-of-100-10-and-1-mbps-for-throttled-bundles.md) |
| v0.4.0 | Each customer pays the prices of the products they bought | [ADR-0850](../decisions/ADR-0850-the-chf-rates-each-customer-from-the-products-they-bought.md) |
| v0.4.0 | Own prices abroad, by radio (5G, Wi-Fi) and by UPF | [ADR-0851](../decisions/ADR-0851-the-smf-tells-the-chf-the-networks-the-radio-and-the-upf-of.md) |
| v0.4.0 | Combo of data, VoNR, VoLTE, 2G and 3G calls and SMS, for consumers and business | [ADR-0856](../decisions/ADR-0856-charged-vonr-volte-2g-3g-and-sms-traffic-for-the-load-runs.md), [ADR-0857](../decisions/ADR-0857-the-bundles-and-the-100-000-customers-of-the-load-run.md) |
| v0.4.0 | MMS, Edge services, Nearby discovery, API calls | [ADR-0926](../decisions/ADR-0926-the-mmsc-charges-sending-and-fetching-a-multimedia-message.md), [ADR-0927](../decisions/ADR-0927-the-ees-registers-edge-application-servers-and-is-charged.md), [ADR-0928](../decisions/ADR-0928-a-5g-ddnmf-lets-phones-find-each-other-nearby-and-charges.md), [ADR-0897](../decisions/ADR-0897-api-calls-through-the-nef-are-charged-at-the-chf.md) |
| v0.4.0 | Prices for each network slice (S-NSSAI), and bundles that a family or a department shares for every service | [ADR-0303](../decisions/archive/ADR-0303-attribute-based-rating-c7-and-the-mechanism-c1-c2-c5-are.md), [ADR-0307](../decisions/archive/ADR-0307-shared-family-group-buckets-the-standard-already-had-the.md), [ADR-0968](../decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md) |
| v0.5.0, planned | Company hierarchy: company, departments and employees share every service, with a limit at each level | built for v0.5.0 ([ADR-0987](../decisions/ADR-0987-a-company-s-shared-balance-has-a-limit-for-each-department.md)); planned in [ADR-0968](../decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md) |
| v0.5.0, planned | Partner applications (CAPIF): an app of a partner is onboarded, gets a token for the APIs it may use, and pays for each call | built for v0.5.0 ([ADR-0993](../decisions/ADR-0993-the-capif-core-function-serves-all-apis-of-ts-29-222.md), [ADR-0994](../decisions/ADR-0994-the-nef-the-uae-server-the-vae-server-and-the-ees-are-api.md)) |
| v0.5.0, planned | Drone traffic management: a price for each request of a drone system about control modes, no-transmit zones, collision warnings and flight paths | built for v0.5.0 ([ADR-0996](../decisions/ADR-0996-the-uae-server-sends-messages-to-drones-and-serves-all-its.md)) |
| v0.5.0, planned | Connected vehicle services: a price for each request of a vehicle application about messages, groups, sessions, radio settings and quality | built for v0.5.0 ([ADR-0997](../decisions/ADR-0997-the-vae-server-sends-messages-to-vehicles-and-serves-ten-of.md)) |
| v0.5.0, planned | Packages for drone operators, vehicle fleets, warehouses, partners, a whole company, drone delivery, remote driving and rescue teams; passes for a week, a month, a drone, an event and a journey; pocket money | built for v0.5.0 ([ADR-1000](../decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)) |
| v0.5.0, planned | Analytics for business customers: a price for each request about data network performance, Wi-Fi performance or how users spread | NWDAF analytics, sold through the NEF's API calls; not built as a product yet |
| v0.6.0, planned | Any product from the operator's screen: a price can depend on any parameter of the charging messages, and the 53 ideas and 55 packages are ready to load into the form | built for v0.6.0 ([ADR-1042](../decisions/ADR-1042-every-parameter-of-a-protocol-can-be-used-in-a-price.md), [ADR-1043](../decisions/ADR-1043-products-purses-and-what-prices-depend-on-are-set-on-the.md)) |
| v0.6.0, planned | Prices by any parameter of any network function: a setting names the operation and the parameter | built for v0.6.0 ([ADR-1044](../decisions/ADR-1044-any-parameter-of-any-network-function-can-decide-a-price-by.md)); also of the messages between radio and core ([ADR-1046](../decisions/ADR-1046-a-price-can-ask-for-any-parameter-of-an-ngap-message.md)) of a phone's calls ([ADR-1047](../decisions/ADR-1047-a-price-can-ask-for-any-parameter-of-a-sip-message-of-a.md)) of the user plane ([ADR-1048](../decisions/ADR-1048-a-price-can-ask-for-any-parameter-of-a-pfcp-message.md)) and of what the phone itself says ([ADR-1050](../decisions/ADR-1050-a-price-can-ask-for-any-parameter-of-a-nas-message.md)) |
| v0.6.0, planned | Edge near you: the phone is told the nearest edge site with its application, and the next one when it moves | built for v0.6.0 ([ADR-1032](../decisions/ADR-1032-the-edge-configuration-server-and-the-rest-of-the-ees.md)) |
| v0.6.0, planned | Edge abroad: a partner operator's edge site for a phone without one here; Team play: one common server for a group | built for v0.6.0 ([ADR-1045](../decisions/ADR-1045-the-edge-configuration-server-works-with-partners-and-keeps.md)) |

**Which product applies to which customer** ([ADR-0850](../decisions/ADR-0850-the-chf-rates-each-customer-from-the-products-they-bought.md)): with
`customer_products.enabled` in `config/chf.json`, the CHF rates each customer only from the products
they bought, then from the operator's standard tariff, and a postpaid customer needs no balance. It
is off by default; off, every customer is rated from the first catalogue price that matches, so
different products must then differ by slice, data network or rating group.

**Throttled bundles** ([ADR-0855](../decisions/ADR-0855-speed-levels-of-100-10-and-1-mbps-for-throttled-bundles.md)): the shipped `speed-limit` counter takes a customer to 100, 10 and 1 Mbps
as their monthly spending rises. A customer gets it through a network profile with `policy_counter`; everyone else keeps
their speed. **Roaming-, radio- and UPF-specific prices** ([ADR-0851](../decisions/ADR-0851-the-smf-tells-the-chf-the-networks-the-radio-and-the-upf-of.md)): the SMF tells the CHF the networks,
the radio type and the UPF of each session.

**Load traffic for voice and SMS** ([ADR-0856](../decisions/ADR-0856-charged-vonr-volte-2g-3g-and-sms-traffic-for-the-load-runs.md)): `tools/service-traffic-gen` charges VoNR, VoLTE,
3G and 2G calls at the CHF and sends SMS from phone to phone, at a fixed rate. The calls exist at the charging
interfaces only: no SIP, radio or voice packets.

**Customers and bundles for load runs** ([ADR-0857](../decisions/ADR-0857-the-bundles-and-the-100-000-customers-of-the-load-run.md)): `scripts/e2e-voice/seed_bundles.py`
creates nine consumer and enterprise bundles, Combo included, and onboards customers with them through the order API.

**Every `Partial` row above is committed work, not a permanent state** (ADR-0300, user-directed): a
standard telco has to be able to sell all of them. The attribute-based mechanism that paragraph
planned is built (ADR-0303): any attribute arriving at CHF on N40 or N28 -- `sNssai`, `uPFID`, `dnn`,
`ratType`, `servingNetworkId` -- can both rate and scope a product, so "10 GB on slice 1, 5 GB on
slice 10, or an allowance tied to a UPF" are configurations of one mechanism. What is still open
are the three `Partial` rows: unit pooling across voice and data, roaming settlement, and postpaid
bill delivery. TAP OUT batch construction and TAP IN validation are built (ADR-0306,
`bss/roaming-interconnect`, on top of `libs/tap3-core`, GSMA TD.57 TAP 3.12); real roaming CDR file
ingestion and settlement are not. RAP (TD.32) and NRTRDE (TD.35) remain unstarted and would need
those documents.

AI-assisted quota sizing (ONNX, in-process) adjusts **volume** grants only; service-specific-unit
grants are deliberately excluded (ADR-0248's own disclosed scope).

**Phase 7 requirement (user-directed, ADR-0289):** every product configuration surface above must be
editable **from the GUI** — no product, tariff, quota, throttle or partner change may require editing
a file or a database by hand. Concretely that means TMF620 offerings and prices including their
`prodSpecCharValueUse` characteristics, TMF654 balance buckets and top-ups, the N28 spending-limit
`policy_counter_actions` mapping, NSACF slice admission quotas, and TMF651 interconnect agreements.
All of them are already JSON-shaped data behind real APIs, which is what makes the GUI a rendering
problem rather than a re-architecture.

Full phase plan: [`PROMPT.md`](../../PROMPT.md).

<h2 align="center">What that means in practice</h2>

**On charging — the whole surface, not a demo slice.**

- **All 25 charging-information types TS 32.291 defines** are detected, scoped and stored — the
  complete set, not a convenient subset.
- **Charge anything that arrives.** 5G N40, 4G Diameter Gy and CAMEL/CAP all rate from the *same*
  catalog against the *same* offerings. A tariff written once prices the 5G session, the legacy
  data session and the CAMEL voice call.
- **613 AVP names** generated from TS 32.299 and agreed by four independent derivations before a
  single one is emitted, so a Gy attribute is scopable **by name**, never only by number — and an
  AVP the dictionary has never heard of is still scopable the moment it arrives.
- **Duplicate-safe by construction.** TS 29.500 clause 5.2.8 idempotency keys are claimed
  atomically *before* a charging request is processed, so a retransmitted Release cannot
  double-charge or orphan a session.
- **5,000,000 CDR rows driven through the real N40 path and rated** (ADR-0455, 2026-10-05): 1,240,000
  sessions plus 10,000 warm-up over 99,999 distinct subscribers (Consumer and Enterprise), four CHFs,
  host Release binaries on a single host, `failed=0` and no error or critical log lines on any CHF,
  at 35.7 sessions/s. The earlier 3.3M-row corpus granted nothing and cost nothing, so it is not a
  charging result. Not measured: the feature table against the raw CDRs beyond row and subscriber
  counts, and anything on more than one host.

**On AI — advisory, auditable, and switchable off.**

- **Inference is in-process C++** via ONNX Runtime. No Python anywhere on the runtime path, ever;
  training is a sidecar that produces an artifact, not a dependency.
- **AI quota sizing ships with a kill switch, default OFF.** Billing is not a place to discover
  what a model does.
- **Every AI-influenced decision is auditable**: the RatingDecision row records the model id and
  version, the input feature vector, the output score, and *which deterministic bound actually
  applied* — so an operator can always answer "why was I charged this?"
- **One feature store, computed once** from CHF's own CDRs, so a model, a revenue query and a bill
  run cannot quietly disagree about the same subscriber's usage.
- **Every model versioned in MLflow** with training-data lineage and a drift path through
  `Nnwdaf_MLModelMonitor`.
