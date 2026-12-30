# Sensing with the 5G network (ISAC): what Release 19 asks for, and what we can build

Integrated Sensing and Communication: the radio finds and follows things that have no phone, such as a drone over an
airport, from the echoes of its own signals. This is an analysis, not a design ([ADR-0984](decisions/ADR-0984-sensing-isac-waits-for-a-3gpp-architecture.md)).

## The answer in short

- Release 19 has **requirements** for sensing: TS 22.137 V19.1.0, "5G wireless sensing service".
- It has **no architecture, no procedures and no API**. TS 23.501, 23.502, 23.288 and 38.413 of Release 19 do not name
  the service, and none of the Release 19 OpenAPI files does.
- So nothing can be built to the standard today. A sensing function of our own would mean invented interfaces, which this project does not do.
- Several parts of the core will be needed whatever the architecture is. They exist; the table below names them.

## Requirement by requirement

"Ready" means that the core has a function which does this for another service today. It does not do it for sensing.

| TS 22.137 | What is asked | What the core has | What is missing |
|---|---|---|---|
| 5.2.1 | Detect and follow objects in an area | – | The radio's measurements, the function that turns them into a result, and the way between them |
| 5.2.1 | Switch sensing on and off by place and load | Ready: load of slices and congestion of areas from the NWDAF; areas as tracking areas and cells | Who tells the base station, and with which message |
| 5.2.1 | Use data of cameras and other sensors, with consent | Partly: the UDM and the UDR keep user consent | A format and an interface for the data |
| 5.2.1 | Priority between sensing and communication | Ready for communication: QoS and slices | How sensing takes its share of the radio |
| 5.2.1 | Go on when the object moves; roaming | Ready for phones: handover and the roaming interfaces | An object has no subscription and no session |
| 5.2.2 | Allow and withdraw transmitters and receivers, by place, time and accuracy | Similar: authorization of drones (ADR-0971), vehicles (ADR-0976) and tag readers (ADR-0979) | A subscription for sensing in the UDM |
| 5.2.3 | A third party asks for sensing and is told when something enters an area | Similar: the NEF authorizes, limits and charges applications, and relays the same kind of request for tags (ADR-0981) | The API. It must come from TS 29.522 |
| 5.2.3 | Say how well sensing works in an area | Similar: analytics of the NWDAF through the NEF | An analytics ID for it |
| 5.2.4 | Protect data and results; only authorized parties get them | Ready: mutual TLS and OAuth2 on every interface | The protection on the way from the radio |
| 5.2.4 | Link a result with a subscriber only with consent | Partly: consent, as above | The rule for people who have no phone; TS 22.137 leaves it to regulation |
| 5.2.5 | Charge by quality and duration | Ready: the CHF prices any unit, by time or by request; the NEF has a price for each API (ADR-0981) | The charging information, by a TS of the 32 series |

## The performance that is asked for

TS 22.137 table 6.2-1 has seven categories. They show that most of the work is in the radio, not in the core.

| Category | Position, horizontal / vertical | Latest result after | A new result each |
|---|---|---|---|
| 1 Objects, coarse | 10 m / 10 m | 1 s | 1 s |
| 2 Objects outdoors | 2 m / 5 m | 1 s | 0.2 s |
| 3 Objects, fine | 1 m / 1 m | 100 ms or 1 s; 5 s on a highway | 0.05 to 1 s |
| 4 Objects, finest | 0.5 m / 0.5 m | 100 ms to 5 s | 0.1 s |
| 5 Rain, flood | 10 m / 0.2 m | 60 s | 60 to 600 s |
| 6 Motion of people | – | 60 s | 60 s |
| 7 Gestures | 0.2 m / 0.2 m | 5 to 50 ms | 0.1 s |

Category 7 leaves the core only a few milliseconds. Such results would have to be made and used near the base station.

## What we do

1. **Now:** nothing under the name of sensing. No API, no network function, no product.
2. **What helps already:** the drone, vehicle and tag functions of v0.5.0. A drone that cooperates is known today by its registration
   and position (ADR-0972, ADR-0973). Sensing would add the drones that do not.
3. **When 3GPP publishes stage 2 and the OpenAPI files:** first the NEF API with charging, then the new function, each with its
   procedure list for approval. The base station can be simulated, as for tags.
4. **What cannot be simulated honestly:** accuracy. The figures above need a radio that senses; a simulated echo proves only the core.

## Before any product

Sensing can follow people who carry no phone (TS 22.137 4.3). An operator needs a legal basis for it in each country. Areas that must not
be sensed, the time that results are kept, and a record of who asked for what belong into the first design, not into a later one.
